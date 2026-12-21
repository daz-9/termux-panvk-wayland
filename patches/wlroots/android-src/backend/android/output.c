#include <assert.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

struct android_sync_file_info {
	char name[32];
	int32_t status;
	uint32_t flags;
	uint32_t num_fences;
	uint32_t pad;
	uint64_t sync_fence_info;
};
#define ANDROID_SYNC_IOC_FILE_INFO _IOWR('>', 4, struct android_sync_file_info)

#include "backend/android.h"
#include "render/drm_format_set.h"
#include <wlr/interfaces/wlr_output.h>
#include "wlr/render/allocator.h"

/* Small lock-protected table mapping wlr_buffer* -> acquire sync_file FD. */
#define FENCE_SLOTS 32
static struct {
	pthread_mutex_t lock;
	struct {
		struct wlr_buffer *buf;
		int fd;
	} slots[FENCE_SLOTS];
} fence_table = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
};

void wlr_android_buffer_set_acquire_fence(struct wlr_buffer *buffer, int fence_fd) {
	if (!buffer || fence_fd < 0) {
		return;
	}
	pthread_mutex_lock(&fence_table.lock);
	int free_idx = -1;
	for (int i = 0; i < FENCE_SLOTS; i++) {
		if (fence_table.slots[i].buf == buffer) {
			if (fence_table.slots[i].fd >= 0) {
				close(fence_table.slots[i].fd);
			}
			fence_table.slots[i].fd = fence_fd;
			pthread_mutex_unlock(&fence_table.lock);
			return;
		}
		if (free_idx < 0 && fence_table.slots[i].buf == NULL) {
			free_idx = i;
		}
	}
	if (free_idx >= 0) {
		fence_table.slots[free_idx].buf = buffer;
		fence_table.slots[free_idx].fd = fence_fd;
		pthread_mutex_unlock(&fence_table.lock);
		return;
	}
	pthread_mutex_unlock(&fence_table.lock);
	close(fence_fd);
}

int wlr_android_buffer_take_acquire_fence(struct wlr_buffer *buffer) {
	if (!buffer) {
		return -1;
	}
	pthread_mutex_lock(&fence_table.lock);
	for (int i = 0; i < FENCE_SLOTS; i++) {
		if (fence_table.slots[i].buf == buffer) {
			int fd = fence_table.slots[i].fd;
			fence_table.slots[i].buf = NULL;
			fence_table.slots[i].fd = -1;
			pthread_mutex_unlock(&fence_table.lock);
			return fd;
		}
	}
	pthread_mutex_unlock(&fence_table.lock);
	return -1;
}

static int target_refresh_hz(void) {
	const char *env = getenv("HYPR_ANDROID_HZ");
	if (env && *env) {
		int hz = atoi(env);
		if (hz >= 30 && hz <= 240) {
			return hz;
		}
	}
	return 90;
}

static struct wlr_android_output *android_output_from_output(struct wlr_output *wlr_output) {
	assert(wlr_output_is_android(wlr_output));
	return (struct wlr_android_output *)wlr_output;
}

struct tx_cb_ctx {
	pthread_mutex_t lock;
	bool alive;
	int complete_fd;
};

static bool output_test(struct wlr_output *wlr_output, const struct wlr_output_state *state) {
	(void)wlr_output;
	(void)state;
	return true;
}

static void on_tx_complete(void *ctx, void *stats) {
	(void)stats;
	struct tx_cb_ctx *cb = ctx;
	pthread_mutex_lock(&cb->lock);
	if (cb->alive && cb->complete_fd >= 0) {
		eventfd_write(cb->complete_fd, 1);
	}
	pthread_mutex_unlock(&cb->lock);
}

static int handle_tx_complete(int fd, uint32_t mask, void *data) {
	(void)mask;
	struct wlr_android_output *output = data;
	eventfd_t count = 0;
	if (eventfd_read(fd, &count) < 0) {
		return 0;
	}

	if (output->current_buffer) {
		wlr_buffer_unlock(output->current_buffer);
	}
	output->current_buffer = output->pending_buffer;
	output->pending_buffer = NULL;
	output->frame_pending = false;

	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	struct wlr_output_event_present present_event = {
		.output = &output->wlr_output,
		.commit_seq = output->wlr_output.commit_seq,
		.presented = true,
		.when = t,
		.flags = WLR_OUTPUT_PRESENT_ZERO_COPY | WLR_OUTPUT_PRESENT_HW_COMPLETION,
	};
	wlr_output_send_present(&output->wlr_output, &present_event);
	wlr_output_send_frame(&output->wlr_output);
	return 0;
}

static int handle_frame_timer(void *data) {
	struct wlr_android_output *output = data;
	if (!output->frame_pending) {
		wlr_output_send_frame(&output->wlr_output);
	}
	return 0;
}

static bool output_commit(struct wlr_output *wlr_output, const struct wlr_output_state *state) {
	struct wlr_android_output *output = android_output_from_output(wlr_output);
	if (!output_test(wlr_output, state)) {
		return false;
	}
	if (!(state->committed & WLR_OUTPUT_STATE_BUFFER) || !output->surface_control) {
		return true;
	}

	void *ahb = wlr_ahb_buffer_get_ahb(state->buffer);
	if (!ahb) {
		wlr_log(WLR_ERROR, "android output: buffer is not an AHardwareBuffer");
		return false;
	}

	int fence_fd = wlr_android_buffer_take_acquire_fence(state->buffer);
	/* SurfaceFlinger requires a real sync_file FD, never an eventfd. */
	if (fence_fd >= 0) {
		struct android_sync_file_info sfi = {0};
		if (ioctl(fence_fd, ANDROID_SYNC_IOC_FILE_INFO, &sfi) != 0) {
			struct pollfd pfd = { .fd = fence_fd, .events = POLLIN };
			int pr;
			do {
				pr = poll(&pfd, 1, 1000);
			} while (pr < 0 && errno == EINTR);
			close(fence_fd);
			fence_fd = -1;
		}
	}
	struct wlr_android_sc_api *sc = &output->backend->sc;
	void *tx = sc->tx_create();
	if (!tx) {
		if (fence_fd >= 0) {
			close(fence_fd);
		}
		return false;
	}

	wlr_buffer_lock(state->buffer);
	if (output->pending_buffer) {
		wlr_buffer_unlock(output->pending_buffer);
	}
	output->pending_buffer = state->buffer;
	output->frame_pending = true;

	struct {
		int32_t left, top, right, bottom;
	} src = { 0, 0, state->buffer->width, state->buffer->height },
	  dst = { 0, 0, output->width > 0 ? output->width : state->buffer->width,
	          output->height > 0 ? output->height : state->buffer->height };
	static bool logged_first = false;
	if (!logged_first) {
		logged_first = true;
		wlr_log(WLR_INFO, "android output: first commit buf=%dx%d out=%dx%d fence=%d",
			state->buffer->width, state->buffer->height, dst.right, dst.bottom, fence_fd);
	}
	if (fence_fd < 0) {
		wlr_log(WLR_DEBUG, "android output: commit without acquire fence (buf=%dx%d)",
			state->buffer->width, state->buffer->height);
	}

	sc->tx_set_visibility(tx, output->surface_control, 1 /* SHOW */);
	if (sc->tx_set_transparency) {
		sc->tx_set_transparency(tx, output->surface_control, 2 /* OPAQUE */);
	}
	if (sc->tx_set_geometry) {
		sc->tx_set_geometry(tx, output->surface_control, &src, &dst, 0);
	}
	sc->tx_set_buffer(tx, output->surface_control, ahb, fence_fd);
	sc->tx_set_on_complete(tx, output->tx_ctx, on_tx_complete);
	sc->tx_apply(tx);
	sc->tx_delete(tx);
	return true;
}

static const struct wlr_drm_format_set *output_get_primary_formats(
		struct wlr_output *wlr_output, uint32_t buffer_caps) {
	(void)wlr_output;
	(void)buffer_caps;
	static struct wlr_drm_format_set formats = {0};
	if (formats.len == 0) {
		wlr_drm_format_set_add(&formats, DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR);
		wlr_drm_format_set_add(&formats, DRM_FORMAT_XBGR8888, DRM_FORMAT_MOD_LINEAR);
	}
	return &formats;
}

void android_output_detach_window(struct wlr_android_output *output) {
	if (output->surface_control) {
		output->backend->sc.sc_release(output->surface_control);
		output->surface_control = NULL;
	}
	if (output->window) {
		output->backend->bridge.release_window(output->window);
		output->window = NULL;
	}
}

void android_output_attach_window(struct wlr_android_output *output,
		ANativeWindow *window, int32_t width, int32_t height) {
	if (!window) {
		return;
	}
	/* Avoid tearing down ASurfaceControl on SURFACE_CHANGED for the same window. */
	if (output->window == window && output->surface_control != NULL) {
		output->backend->bridge.release_window(window);
		if (width > 0) {
			output->width = width;
		}
		if (height > 0) {
			output->height = height;
		}
		if (output->width > 0 && output->height > 0) {
			struct wlr_output_state state;
			wlr_output_state_init(&state);
			wlr_output_state_set_custom_mode(&state, output->width, output->height,
				output->refresh_hz * 1000);
			wlr_output_send_request_state(&output->wlr_output, &state);
			wlr_output_state_finish(&state);
		}
		wl_event_source_timer_update(output->frame_timer, 1);
		return;
	}

	android_output_detach_window(output);
	output->window = window;
	if (width > 0) {
		output->width = width;
	}
	if (height > 0) {
		output->height = height;
	}

	struct wlr_android_sc_api *sc = &output->backend->sc;
	output->surface_control = sc->create_from_window(window, "sway-vulkan");
	if (!output->surface_control) {
		wlr_log(WLR_ERROR, "android output: ASurfaceControl_createFromWindow failed");
		return;
	}

	/* Do not SHOW until the first buffer is attached in output_commit(). */
	if (sc->tx_set_frame_rate) {
		void *tx = sc->tx_create();
		if (tx) {
			sc->tx_set_frame_rate(tx, output->surface_control,
				(float)output->refresh_hz, 1 /* FIXED_SOURCE */);
			sc->tx_apply(tx);
			sc->tx_delete(tx);
		}
	}

	if (output->width > 0 && output->height > 0) {
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_custom_mode(&state, output->width, output->height,
			output->refresh_hz * 1000);
		wlr_output_send_request_state(&output->wlr_output, &state);
		wlr_output_state_finish(&state);
	}
	wl_event_source_timer_update(output->frame_timer, 1);
	wlr_log(WLR_INFO, "android output: attached ANativeWindow %dx%d @ %d Hz",
		output->width, output->height, output->refresh_hz);
}

static void output_destroy(struct wlr_output *wlr_output) {
	struct wlr_android_output *output = android_output_from_output(wlr_output);
	wl_list_remove(&output->link);
	if (output->frame_timer) {
		wl_event_source_remove(output->frame_timer);
	}
	if (output->complete_source) {
		wl_event_source_remove(output->complete_source);
	}
	if (output->tx_ctx) {
		struct tx_cb_ctx *cb = output->tx_ctx;
		pthread_mutex_lock(&cb->lock);
		cb->alive = false;
		cb->complete_fd = -1;
		pthread_mutex_unlock(&cb->lock);
		/* Intentionally leaked (24 bytes) so late Binder callbacks never UAF. */
		output->tx_ctx = NULL;
	}
	if (output->complete_fd >= 0) {
		close(output->complete_fd);
	}
	if (output->pending_buffer) {
		wlr_buffer_unlock(output->pending_buffer);
	}
	if (output->current_buffer) {
		wlr_buffer_unlock(output->current_buffer);
	}
	android_output_detach_window(output);
	free(output);
}

static const struct wlr_output_impl output_impl = {
	.destroy = output_destroy,
	.commit = output_commit,
	.get_primary_formats = output_get_primary_formats,
};

bool wlr_output_is_android(struct wlr_output *wlr_output) {
	return wlr_output->impl == &output_impl;
}

struct wlr_output *wlr_android_output_create(struct wlr_backend *wlr_backend) {
	struct wlr_android_backend *backend = android_backend_from_backend(wlr_backend);
	if (!backend->started) {
		++backend->requested_outputs;
		return NULL;
	}

	struct wlr_android_output *output = calloc(1, sizeof(*output));
	if (!output) {
		return NULL;
	}
	output->backend = backend;
	output->refresh_hz = target_refresh_hz();
	output->width = 2560;
	output->height = 1600;

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_render_format(&state, DRM_FORMAT_ABGR8888);
	wlr_output_state_set_transform(&state, WL_OUTPUT_TRANSFORM_NORMAL);
	wlr_output_state_set_custom_mode(&state, output->width, output->height,
		output->refresh_hz * 1000);
	wlr_output_init(&output->wlr_output, &backend->backend, &output_impl, backend->loop, &state);
	wlr_output_state_finish(&state);

	wlr_output_set_name(&output->wlr_output, "ANDROID-1");
	wlr_output_set_description(&output->wlr_output, "Android ANativeWindow (ASurfaceTransaction)");
	backend->touch.output_name = strdup("ANDROID-1");
	backend->pointer.output_name = strdup("ANDROID-1");

	output->complete_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK | EFD_SEMAPHORE);
	struct tx_cb_ctx *cb = calloc(1, sizeof(*cb));
	pthread_mutex_init(&cb->lock, NULL);
	cb->alive = true;
	cb->complete_fd = output->complete_fd;
	output->tx_ctx = cb;
	output->complete_source = wl_event_loop_add_fd(
		backend->loop, output->complete_fd, WL_EVENT_READABLE, handle_tx_complete, output);
	output->frame_timer = wl_event_loop_add_timer(backend->loop, handle_frame_timer, output);

	wl_list_insert(&backend->outputs, &output->link);
	wl_signal_emit_mutable(&backend->backend.events.new_output, &output->wlr_output);

	int32_t w = 0, h = 0;
	ANativeWindow *win = backend->bridge.wait_for_window(15000, &w, &h);
	if (win) {
		android_output_attach_window(output, win, w, h);
	} else {
		wlr_log(WLR_ERROR, "android output: timed out waiting for ANativeWindow");
	}
	return &output->wlr_output;
}
