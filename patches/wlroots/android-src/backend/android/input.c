#include "backend/android.h"

void android_handle_input_event(struct wlr_android_backend *backend,
		struct wlr_android_output *output, const hypr_bridge_event_t *ev) {
	double w = output->width > 0 ? (double)output->width : 1.0;
	double h = output->height > 0 ? (double)output->height : 1.0;

	switch (ev->type) {
	case HYPR_BRIDGE_EV_TOUCH: {
		double nx = (double)ev->data.touch.x / w;
		double ny = (double)ev->data.touch.y / h;
		if (ev->data.touch.action == HYPR_BRIDGE_TOUCH_DOWN) {
			struct wlr_touch_down_event e = {
				.touch = &backend->touch,
				.time_msec = ev->time_ms,
				.touch_id = ev->data.touch.pointer_id,
				.x = nx,
				.y = ny,
			};
			wl_signal_emit_mutable(&backend->touch.events.down, &e);
		} else if (ev->data.touch.action == HYPR_BRIDGE_TOUCH_UP) {
			struct wlr_touch_up_event e = {
				.touch = &backend->touch,
				.time_msec = ev->time_ms,
				.touch_id = ev->data.touch.pointer_id,
			};
			wl_signal_emit_mutable(&backend->touch.events.up, &e);
		} else if (ev->data.touch.action == HYPR_BRIDGE_TOUCH_MOVE) {
			struct wlr_touch_motion_event e = {
				.touch = &backend->touch,
				.time_msec = ev->time_ms,
				.touch_id = ev->data.touch.pointer_id,
				.x = nx,
				.y = ny,
			};
			wl_signal_emit_mutable(&backend->touch.events.motion, &e);
		} else if (ev->data.touch.action == HYPR_BRIDGE_TOUCH_CANCEL) {
			struct wlr_touch_cancel_event e = {
				.touch = &backend->touch,
				.time_msec = ev->time_ms,
				.touch_id = ev->data.touch.pointer_id,
			};
			wl_signal_emit_mutable(&backend->touch.events.cancel, &e);
		}
		wl_signal_emit_mutable(&backend->touch.events.frame, NULL);
		break;
	}
	case HYPR_BRIDGE_EV_POINTER_MOTION: {
		struct wlr_pointer_motion_absolute_event e = {
			.pointer = &backend->pointer,
			.time_msec = ev->time_ms,
			.x = (double)ev->data.motion.x / w,
			.y = (double)ev->data.motion.y / h,
		};
		wl_signal_emit_mutable(&backend->pointer.events.motion_absolute, &e);
		wl_signal_emit_mutable(&backend->pointer.events.frame, &backend->pointer);
		break;
	}
	case HYPR_BRIDGE_EV_POINTER_BUTTON: {
		struct wlr_pointer_button_event e = {
			.pointer = &backend->pointer,
			.time_msec = ev->time_ms,
			.button = ev->data.button.linux_button,
			.state = ev->data.button.pressed ?
				WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED,
		};
		wl_signal_emit_mutable(&backend->pointer.events.button, &e);
		wl_signal_emit_mutable(&backend->pointer.events.frame, &backend->pointer);
		break;
	}
	case HYPR_BRIDGE_EV_POINTER_SCROLL: {
		if (ev->data.scroll.v_scroll != 0.0f) {
			struct wlr_pointer_axis_event e = {
				.pointer = &backend->pointer,
				.time_msec = ev->time_ms,
				.source = WL_POINTER_AXIS_SOURCE_WHEEL,
				.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL,
				.delta = (double)-ev->data.scroll.v_scroll * 15.0,
				.delta_discrete = (int32_t)(-ev->data.scroll.v_scroll * 120.0f),
			};
			wl_signal_emit_mutable(&backend->pointer.events.axis, &e);
		}
		if (ev->data.scroll.h_scroll != 0.0f) {
			struct wlr_pointer_axis_event e = {
				.pointer = &backend->pointer,
				.time_msec = ev->time_ms,
				.source = WL_POINTER_AXIS_SOURCE_WHEEL,
				.orientation = WL_POINTER_AXIS_HORIZONTAL_SCROLL,
				.delta = (double)ev->data.scroll.h_scroll * 15.0,
				.delta_discrete = (int32_t)(ev->data.scroll.h_scroll * 120.0f),
			};
			wl_signal_emit_mutable(&backend->pointer.events.axis, &e);
		}
		wl_signal_emit_mutable(&backend->pointer.events.frame, &backend->pointer);
		break;
	}
	case HYPR_BRIDGE_EV_KEY: {
		struct wlr_keyboard_key_event e = {
			.time_msec = ev->time_ms,
			.keycode = ev->data.key.evdev_keycode,
			.update_state = true,
			.state = ev->data.key.pressed ?
				WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED,
		};
		wlr_keyboard_notify_key(&backend->keyboard, &e);
		break;
	}
	default:
		break;
	}
}
