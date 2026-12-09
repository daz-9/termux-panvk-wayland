#include <android/keycodes.h>
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <xkbcommon/xkbcommon.h>

#include "backend/termuxgui.h"

static void
send_pointer_position(struct wlr_tgui_output *output, double x, double y, uint32_t time_ms) {
    if (output->wlr_output.transform == WL_OUTPUT_TRANSFORM_FLIPPED_180) {
        y = 1.0 - y;
    }
    struct wlr_pointer_motion_absolute_event ev = {
        .pointer = &output->backend->pointer,
        .time_msec = time_ms,
        .x = x,
        .y = y,
    };
    wl_signal_emit_mutable(&output->backend->pointer.events.motion_absolute, &ev);
    wl_signal_emit_mutable(&output->backend->pointer.events.frame, &output->backend->pointer);
}

static void send_pointer_button(struct wlr_tgui_output *output,
                                uint32_t button,
                                enum wl_pointer_button_state state,
                                uint32_t time_ms) {
    struct wlr_pointer_button_event ev = {
        .pointer = &output->backend->pointer,
        .time_msec = time_ms,
        .button = button,
        .state = state,
    };
    wl_signal_emit_mutable(&output->backend->pointer.events.button, &ev);
    wl_signal_emit_mutable(&output->backend->pointer.events.frame, &output->backend->pointer);
}

static void send_pointer_axis(struct wlr_tgui_output *output, int32_t delta, uint64_t time_ms) {
    struct wlr_pointer_axis_event ev = {
        .pointer = &output->backend->pointer,
        .time_msec = time_ms,
        .source = WL_POINTER_AXIS_SOURCE_WHEEL,
        .orientation = WL_POINTER_AXIS_VERTICAL_SCROLL,
        .delta = delta * 15,
        .delta_discrete = delta * WLR_POINTER_AXIS_DISCRETE_STEP,
    };
    wl_signal_emit_mutable(&output->backend->pointer.events.axis, &ev);
    wl_signal_emit_mutable(&output->backend->pointer.events.frame, &output->backend->pointer);
}

static void move_cursor(struct wlr_tgui_output *output, double dx, double dy, uint32_t time_ms) {
    output->cursor_x -= dx;
    output->cursor_y -= dy;

    if (output->cursor_x < 0)
        output->cursor_x = 0;
    if (output->cursor_x > 1)
        output->cursor_x = 1;

    if (output->cursor_y < 0)
        output->cursor_y = 0;
    if (output->cursor_y > 1)
        output->cursor_y = 1;

    send_pointer_position(output, output->cursor_x, output->cursor_y, time_ms);
}

static double clamp01(double v) {
    if (v < 0.0) {
        return 0.0;
    }
    if (v > 1.0) {
        return 1.0;
    }
    return v;
}

static double map_touch_y(const struct wlr_tgui_output *output, int py) {
    double y = clamp01((double) py / output->wlr_output.height);
    if (output->wlr_output.transform == WL_OUTPUT_TRANSFORM_FLIPPED_180) {
        y = 1.0 - y;
    }
    return y;
}

static bool tgui_use_mouse_mode(void) {
    const char *mode = getenv("SWAYFX_TGUI_TOUCH_MODE");
    if (mode == NULL) {
        return false;
    }
    return strcasecmp(mode, "mouse") == 0 ||
           strcasecmp(mode, "touchpad") == 0 ||
           strcasecmp(mode, "pointer") == 0;
}

static void handle_touch_event_direct(tgui_event *e, struct wlr_tgui_output *output, uint64_t time_ms) {
    if (e->touch.pointers == NULL || e->touch.events == 0 || e->touch.num_pointers == 0 ||
        output->wlr_output.width <= 0 || output->wlr_output.height <= 0) {
        return;
    }

    switch (e->touch.action) {
    case TGUI_TOUCH_DOWN:
    case TGUI_TOUCH_POINTER_DOWN: {
        uint32_t idx = e->touch.index < e->touch.num_pointers ? e->touch.index : 0;
        tgui_touch_pointer *p = &e->touch.pointers[0][idx];
        struct wlr_touch_down_event ev = {
            .touch = &output->backend->touch,
            .time_msec = time_ms,
            .touch_id = p->id,
            .x = clamp01((double) p->x / output->wlr_output.width),
            .y = map_touch_y(output, p->y),
        };
        wl_signal_emit_mutable(&output->backend->touch.events.down, &ev);
        wl_signal_emit_mutable(&output->backend->touch.events.frame, NULL);
        break;
    }
    case TGUI_TOUCH_UP:
    case TGUI_TOUCH_POINTER_UP: {
        uint32_t idx = e->touch.index < e->touch.num_pointers ? e->touch.index : 0;
        tgui_touch_pointer *p = &e->touch.pointers[0][idx];
        struct wlr_touch_up_event ev = {
            .touch = &output->backend->touch,
            .time_msec = time_ms,
            .touch_id = p->id,
        };
        wl_signal_emit_mutable(&output->backend->touch.events.up, &ev);
        wl_signal_emit_mutable(&output->backend->touch.events.frame, NULL);
        break;
    }
    case TGUI_TOUCH_MOVE: {
        for (uint32_t ev_i = 0; ev_i < e->touch.events; ev_i++) {
            if (e->touch.pointers[ev_i] == NULL) {
                continue;
            }
            for (uint32_t i = 0; i < e->touch.num_pointers; i++) {
                tgui_touch_pointer *p = &e->touch.pointers[ev_i][i];
                struct wlr_touch_motion_event ev = {
                    .touch = &output->backend->touch,
                    .time_msec = time_ms,
                    .touch_id = p->id,
                    .x = clamp01((double) p->x / output->wlr_output.width),
                    .y = map_touch_y(output, p->y),
                };
                wl_signal_emit_mutable(&output->backend->touch.events.motion, &ev);
            }
            wl_signal_emit_mutable(&output->backend->touch.events.frame, NULL);
        }
        break;
    }
    case TGUI_TOUCH_CANCEL: {
        for (uint32_t i = 0; i < e->touch.num_pointers; i++) {
            tgui_touch_pointer *p = &e->touch.pointers[0][i];
            struct wlr_touch_cancel_event ev = {
                .touch = &output->backend->touch,
                .time_msec = time_ms,
                .touch_id = p->id,
            };
            wl_signal_emit_mutable(&output->backend->touch.events.cancel, &ev);
        }
        wl_signal_emit_mutable(&output->backend->touch.events.frame, NULL);
        break;
    }
    default:
        break;
    }
}

static void handle_touch_event_mouse(tgui_event *e, struct wlr_tgui_output *output, uint64_t time_ms) {
    if (e->touch.pointers == NULL || e->touch.events == 0 || e->touch.num_pointers == 0 ||
        output->wlr_output.width <= 0 || output->wlr_output.height <= 0) {
        return;
    }
    switch (e->touch.action) {
    case TGUI_TOUCH_DOWN: {
        uint32_t idx = e->touch.index < e->touch.num_pointers ? e->touch.index : 0;
        tgui_touch_pointer *p = &e->touch.pointers[0][idx];
        memset(&output->touch_pointer, 0, sizeof(output->touch_pointer));
        output->touch_pointer.id = p->id;
        output->touch_pointer.max = 0;
        output->touch_pointer.x = (double) p->x / output->wlr_output.width;
        output->touch_pointer.y = (double) p->y / output->wlr_output.height;
        output->touch_pointer.time_ms = time_ms;
        break;
    }
    case TGUI_TOUCH_UP:
    case TGUI_TOUCH_POINTER_UP: {
        uint32_t idx = e->touch.index < e->touch.num_pointers ? e->touch.index : 0;
        tgui_touch_pointer *p = &e->touch.pointers[0][idx];
        if (p->id == output->touch_pointer.id) {
            if (time_ms - output->touch_pointer.time_ms < 200 &&
                output->touch_pointer.down == false && output->touch_pointer.moved == false) {
                if (output->touch_pointer.max > 1) {
                    send_pointer_button(output, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, time_ms++);
                    send_pointer_button(output, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, time_ms);
                } else {
                    send_pointer_button(output, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, time_ms++);
                    output->touch_pointer.down = true;
                }
            }
            if (output->touch_pointer.down) {
                send_pointer_button(output, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, time_ms);
                output->touch_pointer.down = false;
            }
        }
        break;
    }
    case TGUI_TOUCH_MOVE: {
        for (uint32_t i = 0u; i < e->touch.num_pointers; i++) {
            tgui_touch_pointer *p = &e->touch.pointers[0][i];
            if (p->id != output->touch_pointer.id) {
                break;
            }
            double x = (double) p->x / output->wlr_output.width;
            double y = (double) p->y / output->wlr_output.height;
            double px = (double) 1 / output->wlr_output.width;
            double py = (double) 1 / output->wlr_output.height;
            double dx = output->touch_pointer.x - x;
            double dy = output->touch_pointer.y - y;
            if (dx >= px || dx <= -px || dy >= py || dy <= -py) {
                output->touch_pointer.x -= dx;
                output->touch_pointer.y -= dy;
                output->touch_pointer.moved = true;
            }
            if (output->touch_pointer.moved == true && e->touch.num_pointers == 2) {
                static double s;
                s += dy;
                if (s > (double) 150 / output->wlr_output.height) {
                    send_pointer_axis(output, 1, time_ms);
                    s = 0;
                } else if (s < (double) -150 / output->wlr_output.height) {
                    send_pointer_axis(output, -1, time_ms);
                    s = 0;
                }
            } else if (output->touch_pointer.moved == false &&
                       output->touch_pointer.down == false &&
                       time_ms - output->touch_pointer.time_ms > 200) {
                send_pointer_button(output, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, time_ms);
                output->touch_pointer.down = true;
            } else {
                move_cursor(output, dx, dy, time_ms);
            }
        }
        if (e->touch.num_pointers > (uint32_t) output->touch_pointer.max) {
            output->touch_pointer.max = e->touch.num_pointers;
        }
        break;
    }
    default: {
        break;
    }
    }
}

void handle_touch_event(tgui_event *e, struct wlr_tgui_output *output, uint64_t time_ms) {
    if (tgui_use_mouse_mode()) {
        handle_touch_event_mouse(e, output, time_ms);
    } else {
        handle_touch_event_direct(e, output, time_ms);
    }
}

static const struct {
    uint32_t android, linux, wlr_mod;
} keymap[] = {
    { AKEYCODE_0, KEY_0 },
    { AKEYCODE_1, KEY_1 },
    { AKEYCODE_2, KEY_2 },
    { AKEYCODE_3, KEY_3 },
    { AKEYCODE_4, KEY_4 },
    { AKEYCODE_5, KEY_5 },
    { AKEYCODE_6, KEY_6 },
    { AKEYCODE_7, KEY_7 },
    { AKEYCODE_8, KEY_8 },
    { AKEYCODE_9, KEY_9 },
    { AKEYCODE_A, KEY_A },
    { AKEYCODE_B, KEY_B },
    { AKEYCODE_C, KEY_C },
    { AKEYCODE_D, KEY_D },
    { AKEYCODE_E, KEY_E },
    { AKEYCODE_F, KEY_F },
    { AKEYCODE_G, KEY_G },
    { AKEYCODE_H, KEY_H },
    { AKEYCODE_I, KEY_I },
    { AKEYCODE_J, KEY_J },
    { AKEYCODE_K, KEY_K },
    { AKEYCODE_L, KEY_L },
    { AKEYCODE_M, KEY_M },
    { AKEYCODE_N, KEY_N },
    { AKEYCODE_O, KEY_O },
    { AKEYCODE_P, KEY_P },
    { AKEYCODE_Q, KEY_Q },
    { AKEYCODE_R, KEY_R },
    { AKEYCODE_S, KEY_S },
    { AKEYCODE_T, KEY_T },
    { AKEYCODE_U, KEY_U },
    { AKEYCODE_V, KEY_V },
    { AKEYCODE_W, KEY_W },
    { AKEYCODE_X, KEY_X },
    { AKEYCODE_Y, KEY_Y },
    { AKEYCODE_Z, KEY_Z },
    { AKEYCODE_ENTER, KEY_ENTER },
    { AKEYCODE_SPACE, KEY_SPACE },
    { AKEYCODE_DEL, KEY_BACKSPACE },
    { AKEYCODE_FORWARD_DEL, KEY_DELETE },
    { AKEYCODE_ESCAPE, KEY_ESC },
    { AKEYCODE_TAB, KEY_TAB },
    { AKEYCODE_INSERT, KEY_INSERT },
    { AKEYCODE_MOVE_HOME, KEY_HOME },
    { AKEYCODE_MOVE_END, KEY_END },
    { AKEYCODE_PAGE_UP, KEY_PAGEUP },
    { AKEYCODE_PAGE_DOWN, KEY_PAGEDOWN },
    { AKEYCODE_DPAD_UP, KEY_UP },
    { AKEYCODE_DPAD_DOWN, KEY_DOWN },
    { AKEYCODE_DPAD_LEFT, KEY_LEFT },
    { AKEYCODE_DPAD_RIGHT, KEY_RIGHT },
    { AKEYCODE_SHIFT_LEFT, KEY_LEFTSHIFT },
    { AKEYCODE_SHIFT_RIGHT, KEY_RIGHTSHIFT },
    { AKEYCODE_CTRL_LEFT, KEY_LEFTCTRL },
    { AKEYCODE_CTRL_RIGHT, KEY_RIGHTCTRL },
    { AKEYCODE_ALT_LEFT, KEY_LEFTALT },
    { AKEYCODE_ALT_RIGHT, KEY_RIGHTALT },
    { AKEYCODE_META_LEFT, KEY_LEFTMETA },
    { AKEYCODE_META_RIGHT, KEY_RIGHTMETA },
    { AKEYCODE_CAPS_LOCK, KEY_CAPSLOCK },
    { AKEYCODE_NUM_LOCK, KEY_NUMLOCK },
    { AKEYCODE_SCROLL_LOCK, KEY_SCROLLLOCK },
    { AKEYCODE_SYSRQ, KEY_SYSRQ },
    { AKEYCODE_BREAK, KEY_PAUSE },
    { AKEYCODE_MENU, KEY_MENU },
    { AKEYCODE_F1, KEY_F1 },
    { AKEYCODE_F2, KEY_F2 },
    { AKEYCODE_F3, KEY_F3 },
    { AKEYCODE_F4, KEY_F4 },
    { AKEYCODE_F5, KEY_F5 },
    { AKEYCODE_F6, KEY_F6 },
    { AKEYCODE_F7, KEY_F7 },
    { AKEYCODE_F8, KEY_F8 },
    { AKEYCODE_F9, KEY_F9 },
    { AKEYCODE_F10, KEY_F10 },
    { AKEYCODE_F11, KEY_F11 },
    { AKEYCODE_F12, KEY_F12 },
    { AKEYCODE_NUMPAD_0, KEY_KP0 },
    { AKEYCODE_NUMPAD_1, KEY_KP1 },
    { AKEYCODE_NUMPAD_2, KEY_KP2 },
    { AKEYCODE_NUMPAD_3, KEY_KP3 },
    { AKEYCODE_NUMPAD_4, KEY_KP4 },
    { AKEYCODE_NUMPAD_5, KEY_KP5 },
    { AKEYCODE_NUMPAD_6, KEY_KP6 },
    { AKEYCODE_NUMPAD_7, KEY_KP7 },
    { AKEYCODE_NUMPAD_8, KEY_KP8 },
    { AKEYCODE_NUMPAD_9, KEY_KP9 },
    { AKEYCODE_NUMPAD_ENTER, KEY_KPENTER },
    { AKEYCODE_NUMPAD_ADD, KEY_KPPLUS },
    { AKEYCODE_NUMPAD_SUBTRACT, KEY_KPMINUS },
    { AKEYCODE_NUMPAD_MULTIPLY, KEY_KPASTERISK },
    { AKEYCODE_NUMPAD_DIVIDE, KEY_KPSLASH },
    { AKEYCODE_NUMPAD_DOT, KEY_KPDOT },
    { AKEYCODE_NUMPAD_EQUALS, KEY_KPEQUAL },
    { AKEYCODE_NUMPAD_COMMA, KEY_KPCOMMA },
    { AKEYCODE_COMMA, KEY_COMMA },
    { AKEYCODE_PERIOD, KEY_DOT },
    { AKEYCODE_MINUS, KEY_MINUS },
    { AKEYCODE_AT, KEY_2, WLR_MODIFIER_SHIFT },
    { AKEYCODE_STAR, KEY_8, WLR_MODIFIER_SHIFT },
    { AKEYCODE_POUND, KEY_3, WLR_MODIFIER_SHIFT },
    { AKEYCODE_SEMICOLON, KEY_SEMICOLON },
    { AKEYCODE_APOSTROPHE, KEY_APOSTROPHE },
    { AKEYCODE_SLASH, KEY_SLASH },
    { AKEYCODE_EQUALS, KEY_EQUAL },
    { AKEYCODE_PLUS, KEY_EQUAL, WLR_MODIFIER_SHIFT },
    { AKEYCODE_GRAVE, KEY_GRAVE },
    { AKEYCODE_BACKSLASH, KEY_BACKSLASH },
    { AKEYCODE_LEFT_BRACKET, KEY_LEFTBRACE },
    { AKEYCODE_RIGHT_BRACKET, KEY_RIGHTBRACE },
};

static bool get_keycode_and_modifier(uint32_t code, uint32_t *keycode, uint32_t *out_mod) {
    for (size_t i = 0; i < sizeof(keymap) / sizeof(*keymap); i++) {
        if (code == keymap[i].android) {
            *keycode = keymap[i].linux;
            *out_mod = keymap[i].wlr_mod;
            return true;
        }
    }

    return false;
}

static bool is_modifier_keycode(uint32_t linux_key) {
    switch (linux_key) {
    case KEY_LEFTSHIFT:
    case KEY_RIGHTSHIFT:
    case KEY_LEFTCTRL:
    case KEY_RIGHTCTRL:
    case KEY_LEFTALT:
    case KEY_RIGHTALT:
    case KEY_LEFTMETA:
    case KEY_RIGHTMETA:
    case KEY_CAPSLOCK:
    case KEY_NUMLOCK:
    case KEY_SCROLLLOCK:
        return true;
    default:
        return false;
    }
}

void handle_keyboard_event(tgui_event *e, struct wlr_tgui_output *output, uint64_t time_ms) {
    uint32_t keycode = 0, keymap_mod = 0;

    wlr_log(WLR_DEBUG, "tgui key: code=%u cp=%u mod=0x%x down=%d",
            e->key.code, e->key.codePoint, e->key.mod, e->key.down);

    if (!get_keycode_and_modifier(e->key.code, &keycode, &keymap_mod)) {
        wlr_log(WLR_ERROR, "Unhandled keycode %u cp=%u", e->key.code, e->key.codePoint);
        return;
    }

    struct wlr_keyboard *kb = &output->backend->keyboard;
    struct wlr_keyboard_key_event key = {
        .time_msec = time_ms,
        .keycode = keycode,
        .state = e->key.down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED,
        .update_state = true,
    };

    if (is_modifier_keycode(keycode)) {
        wlr_keyboard_notify_key(kb, &key);
        return;
    }

    uint32_t modifiers = keymap_mod | (kb->modifiers.depressed & WLR_MODIFIER_LOGO);
    if (e->key.mod & (TGUI_MOD_LSHIFT | TGUI_MOD_RSHIFT))
        modifiers |= WLR_MODIFIER_SHIFT;
    if (e->key.mod & (TGUI_MOD_LCTRL | TGUI_MOD_RCTRL))
        modifiers |= WLR_MODIFIER_CTRL;
    if (e->key.mod & TGUI_MOD_ALT)
        modifiers |= WLR_MODIFIER_ALT;
    if (e->key.mod & TGUI_MOD_ALT_GR)
        modifiers |= WLR_MODIFIER_MOD5;

    xkb_layout_index_t group = kb->xkb_state
        ? xkb_state_key_get_layout(kb->xkb_state, keycode + 8)
        : 0;
    if (modifiers != kb->modifiers.depressed || group != kb->modifiers.group) {
        wlr_keyboard_notify_modifiers(kb, modifiers, kb->modifiers.latched,
                                      kb->modifiers.locked, group);
    }

    wlr_keyboard_notify_key(kb, &key);
}
