#include <assert.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include "backend/android.h"

static bool load_bridge_api(struct wlr_android_bridge_api *api) {
	void *h = RTLD_DEFAULT;
	api->get_event_fd = dlsym(h, "hypr_bridge_get_event_fd");
	if (!api->get_event_fd) {
		api->lib = dlopen("libhypr_android_bridge.so", RTLD_NOW | RTLD_GLOBAL);
		if (!api->lib) {
			wlr_log(WLR_ERROR, "android backend: libhypr_android_bridge.so not loaded: %s", dlerror());
			return false;
		}
		h = api->lib;
		api->get_event_fd = dlsym(h, "hypr_bridge_get_event_fd");
	}
	api->wait_for_window = dlsym(h, "hypr_bridge_wait_for_window");
	api->acquire_window = dlsym(h, "hypr_bridge_acquire_window");
	api->release_window = dlsym(h, "hypr_bridge_release_window");
	api->poll_event = dlsym(h, "hypr_bridge_poll_event");
	return api->get_event_fd && api->wait_for_window &&
		api->acquire_window && api->release_window && api->poll_event;
}

static bool load_sc_api(struct wlr_android_sc_api *api) {
	api->lib = dlopen("/system/lib64/libandroid.so", RTLD_NOW | RTLD_GLOBAL);
	if (!api->lib) {
		api->lib = dlopen("libandroid.so", RTLD_NOW | RTLD_GLOBAL);
	}
	if (!api->lib) {
		wlr_log(WLR_ERROR, "android backend: dlopen(libandroid.so) failed: %s", dlerror());
		return false;
	}
	api->create_from_window = dlsym(api->lib, "ASurfaceControl_createFromWindow");
	api->sc_release = dlsym(api->lib, "ASurfaceControl_release");
	api->tx_create = dlsym(api->lib, "ASurfaceTransaction_create");
	api->tx_delete = dlsym(api->lib, "ASurfaceTransaction_delete");
	api->tx_set_visibility = dlsym(api->lib, "ASurfaceTransaction_setVisibility");
	api->tx_set_buffer = dlsym(api->lib, "ASurfaceTransaction_setBuffer");
	api->tx_set_transparency = dlsym(api->lib, "ASurfaceTransaction_setBufferTransparency");
	api->tx_set_geometry = dlsym(api->lib, "ASurfaceTransaction_setGeometry");
	api->tx_set_frame_rate = dlsym(api->lib, "ASurfaceTransaction_setFrameRate");
	api->tx_set_on_complete = dlsym(api->lib, "ASurfaceTransaction_setOnComplete");
	api->tx_apply = dlsym(api->lib, "ASurfaceTransaction_apply");
	return api->create_from_window && api->sc_release && api->tx_create &&
		api->tx_delete && api->tx_set_visibility && api->tx_set_buffer &&
		api->tx_set_on_complete && api->tx_apply;
}

static int handle_bridge_events(int fd, uint32_t mask, void *data) {
	(void)fd;
	(void)mask;
	struct wlr_android_backend *backend = data;
	hypr_bridge_event_t ev;

	while (backend->bridge.poll_event(&ev)) {
		struct wlr_android_output *output = NULL;
		if (!wl_list_empty(&backend->outputs)) {
			output = wl_container_of(backend->outputs.next, output, link);
		}
		switch (ev.type) {
		case HYPR_BRIDGE_EV_SURFACE_CREATED:
		case HYPR_BRIDGE_EV_SURFACE_CHANGED:
			if (output != NULL) {
				int32_t w = ev.data.surface.width;
				int32_t h = ev.data.surface.height;
				ANativeWindow *win = backend->bridge.acquire_window(&w, &h);
				if (win != NULL) {
					android_output_attach_window(output, win, w, h);
				}
			}
			break;
		case HYPR_BRIDGE_EV_SURFACE_DESTROYED:
			if (output != NULL) {
				android_output_detach_window(output);
			}
			break;
		case HYPR_BRIDGE_EV_TOUCH:
		case HYPR_BRIDGE_EV_POINTER_MOTION:
		case HYPR_BRIDGE_EV_POINTER_BUTTON:
		case HYPR_BRIDGE_EV_POINTER_SCROLL:
		case HYPR_BRIDGE_EV_KEY:
			if (output != NULL) {
				android_handle_input_event(backend, output, &ev);
			}
			break;
		default:
			break;
		}
	}
	return 0;
}

static bool backend_start(struct wlr_backend *wlr_backend) {
	struct wlr_android_backend *backend = android_backend_from_backend(wlr_backend);
	backend->started = true;
	wlr_log(WLR_INFO, "Starting Android ANativeWindow + ASurfaceTransaction backend");

	wl_signal_emit_mutable(&backend->backend.events.new_input, &backend->keyboard.base);
	wl_signal_emit_mutable(&backend->backend.events.new_input, &backend->pointer.base);
	wl_signal_emit_mutable(&backend->backend.events.new_input, &backend->touch.base);

	size_t n = backend->requested_outputs > 0 ? backend->requested_outputs : 1;
	for (size_t i = 0; i < n; i++) {
		wlr_android_output_create(&backend->backend);
	}
	return true;
}

static void backend_destroy(struct wlr_backend *wlr_backend) {
	struct wlr_android_backend *backend = android_backend_from_backend(wlr_backend);
	wl_list_remove(&backend->event_loop_destroy.link);
	if (backend->event_source) {
		wl_event_source_remove(backend->event_source);
	}

	struct wlr_android_output *output, *tmp;
	wl_list_for_each_safe(output, tmp, &backend->outputs, link) {
		wlr_output_destroy(&output->wlr_output);
	}

	if (backend->allocator) {
		wlr_allocator_destroy(backend->allocator);
	}
	wlr_pointer_finish(&backend->pointer);
	wlr_touch_finish(&backend->touch);
	wlr_keyboard_finish(&backend->keyboard);
	wlr_backend_finish(wlr_backend);
	free(backend);
}

static const struct wlr_backend_impl backend_impl = {
	.start = backend_start,
	.destroy = backend_destroy,
};

static void handle_event_loop_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct wlr_android_backend *backend =
		wl_container_of(listener, backend, event_loop_destroy);
	backend_destroy(&backend->backend);
}

static const struct wlr_pointer_impl android_pointer_impl = { .name = "android-pointer" };
static const struct wlr_touch_impl android_touch_impl = { .name = "android-touch" };
static const struct wlr_keyboard_impl android_keyboard_impl = { .name = "android-keyboard" };

struct wlr_backend *wlr_android_backend_create(struct wl_event_loop *loop) {
	struct wlr_android_backend *backend = calloc(1, sizeof(*backend));
	if (!backend) {
		return NULL;
	}
	if (!load_bridge_api(&backend->bridge)) {
		free(backend);
		return NULL;
	}
	if (!load_sc_api(&backend->sc)) {
		free(backend);
		return NULL;
	}

	wlr_backend_init(&backend->backend, &backend_impl);
	backend->backend.buffer_caps = WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_DATA_PTR;
	backend->loop = loop;
	backend->allocator = wlr_ahb_allocator_create();
	if (!backend->allocator) {
		wlr_log(WLR_ERROR, "android backend: wlr_ahb_allocator_create() failed");
		wlr_backend_finish(&backend->backend);
		free(backend);
		return NULL;
	}

	wlr_pointer_init(&backend->pointer, &android_pointer_impl, "android-pointer");
	wlr_touch_init(&backend->touch, &android_touch_impl, "android-touch");
	wlr_keyboard_init(&backend->keyboard, &android_keyboard_impl, "android-keyboard");
	wl_list_init(&backend->outputs);

	backend->event_loop_destroy.notify = handle_event_loop_destroy;
	wl_event_loop_add_destroy_listener(loop, &backend->event_loop_destroy);

	int efd = backend->bridge.get_event_fd();
	if (efd >= 0) {
		backend->event_source = wl_event_loop_add_fd(
			loop, efd, WL_EVENT_READABLE, handle_bridge_events, backend);
	}
	return &backend->backend;
}

struct wlr_android_backend *android_backend_from_backend(struct wlr_backend *backend) {
	assert(wlr_backend_is_android(backend));
	return (struct wlr_android_backend *)backend;
}

struct wlr_allocator *wlr_android_backend_get_allocator(struct wlr_android_backend *backend) {
	return backend->allocator;
}

bool wlr_backend_is_android(struct wlr_backend *backend) {
	return backend->impl == &backend_impl;
}
