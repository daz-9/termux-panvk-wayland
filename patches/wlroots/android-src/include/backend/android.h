#ifndef BACKEND_ANDROID_H
#define BACKEND_ANDROID_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>
#include <wlr/backend/android.h>
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_pointer.h>
#include <wlr/interfaces/wlr_touch.h>
#include <wlr/render/allocator.h>
#include <wlr/util/log.h>

/* Matches hyprland-android-native/bridge-native/include/hypr_android_bridge.h */
typedef struct ANativeWindow ANativeWindow;

typedef enum {
	HYPR_BRIDGE_EV_NONE = 0,
	HYPR_BRIDGE_EV_SURFACE_CREATED,
	HYPR_BRIDGE_EV_SURFACE_CHANGED,
	HYPR_BRIDGE_EV_SURFACE_DESTROYED,
	HYPR_BRIDGE_EV_TOUCH,
	HYPR_BRIDGE_EV_POINTER_MOTION,
	HYPR_BRIDGE_EV_POINTER_BUTTON,
	HYPR_BRIDGE_EV_POINTER_SCROLL,
	HYPR_BRIDGE_EV_KEY,
	HYPR_BRIDGE_EV_FOCUS,
} hypr_bridge_event_type_t;

typedef enum {
	HYPR_BRIDGE_TOUCH_DOWN = 0,
	HYPR_BRIDGE_TOUCH_UP = 1,
	HYPR_BRIDGE_TOUCH_MOVE = 2,
	HYPR_BRIDGE_TOUCH_CANCEL = 3,
} hypr_bridge_touch_action_t;

typedef struct {
	hypr_bridge_event_type_t type;
	uint32_t time_ms;
	union {
		struct { int32_t width; int32_t height; } surface;
		struct { int32_t action; int32_t pointer_id; float x; float y; } touch;
		struct { float x; float y; } motion;
		struct { uint32_t linux_button; bool pressed; } button;
		struct { float h_scroll; float v_scroll; } scroll;
		struct { uint32_t evdev_keycode; bool pressed; } key;
		struct { bool focused; } focus;
	} data;
} hypr_bridge_event_t;

struct wlr_android_bridge_api {
	void *lib;
	int (*get_event_fd)(void);
	ANativeWindow *(*wait_for_window)(int timeout_ms, int32_t *out_w, int32_t *out_h);
	ANativeWindow *(*acquire_window)(int32_t *out_w, int32_t *out_h);
	void (*release_window)(ANativeWindow *win);
	bool (*poll_event)(hypr_bridge_event_t *out_ev);
};

struct wlr_android_sc_api {
	void *lib;
	void *(*create_from_window)(ANativeWindow *parent, const char *debug_name);
	void (*sc_release)(void *sc);
	void *(*tx_create)(void);
	void (*tx_delete)(void *tx);
	void (*tx_set_visibility)(void *tx, void *sc, int8_t visibility);
	void (*tx_set_buffer)(void *tx, void *sc, void *ahb, int acquire_fence_fd);
	void (*tx_set_transparency)(void *tx, void *sc, int8_t transparency);
	void (*tx_set_geometry)(void *tx, void *sc, const void *src, const void *dst, int32_t transform);
	void (*tx_set_frame_rate)(void *tx, void *sc, float frame_rate, int8_t compat);
	void (*tx_set_on_complete)(void *tx, void *ctx, void (*cb)(void *ctx, void *stats));
	void (*tx_apply)(void *tx);
};

struct wlr_android_output;

struct wlr_android_backend {
	struct wlr_backend backend;
	struct wl_event_loop *loop;
	struct wl_event_source *event_source;
	struct wl_listener event_loop_destroy;
	struct wl_list outputs;

	struct wlr_allocator *allocator;
	struct wlr_pointer pointer;
	struct wlr_touch touch;
	struct wlr_keyboard keyboard;

	struct wlr_android_bridge_api bridge;
	struct wlr_android_sc_api sc;

	bool started;
	size_t requested_outputs;
};

struct wlr_android_output {
	struct wlr_output wlr_output;
	struct wlr_android_backend *backend;
	struct wl_list link;

	ANativeWindow *window;
	void *surface_control;
	int32_t width;
	int32_t height;
	int32_t refresh_hz;

	struct wlr_buffer *current_buffer;
	struct wlr_buffer *pending_buffer;

	int complete_fd;
	void *tx_ctx;
	struct wl_event_source *complete_source;
	struct wl_event_source *frame_timer;
	bool frame_pending;
};

struct wlr_android_backend *android_backend_from_backend(struct wlr_backend *backend);
struct wlr_allocator *wlr_android_backend_get_allocator(struct wlr_android_backend *backend);
void android_handle_input_event(struct wlr_android_backend *backend,
	struct wlr_android_output *output, const hypr_bridge_event_t *ev);
void android_output_attach_window(struct wlr_android_output *output,
	ANativeWindow *window, int32_t width, int32_t height);
void android_output_detach_window(struct wlr_android_output *output);

#endif
