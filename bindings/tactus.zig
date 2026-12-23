// SPDX-License-Identifier: MPL-2.0
//! Thin Zig binding for Tactus.
//!
//! The C library is compiled as part of this module; consumers also need libc
//! (and the platform raw-input libraries pulled in by the module's build).

const std = @import("std");

pub const c = @import("tactus_c");

pub const Handle = c.tactus;
pub const Backend = c.tactus_backend;
pub const EventType = c.tactus_event_type;
pub const Key = c.tactus_key;
pub const Event = c.tactus_event;
pub const Capabilities = c.tactus_capabilities;

pub const backend_none: Backend = c.TACTUS_BACKEND_NONE;
pub const backend_auto: Backend = c.TACTUS_BACKEND_AUTO;
pub const backend_x11_xi2: Backend = c.TACTUS_BACKEND_X11_XI2;
pub const backend_evdev: Backend = c.TACTUS_BACKEND_EVDEV;
pub const backend_win32: Backend = c.TACTUS_BACKEND_WIN32;
pub const backend_macos_hid: Backend = c.TACTUS_BACKEND_MACOS_HID;
pub const backend_fake: Backend = c.TACTUS_BACKEND_FAKE;
pub const backend_wayland: Backend = c.TACTUS_BACKEND_WAYLAND;

pub const event_mouse_motion: EventType = c.TACTUS_EVENT_MOUSE_MOTION;
pub const event_mouse_button: EventType = c.TACTUS_EVENT_MOUSE_BUTTON;
pub const event_wheel: EventType = c.TACTUS_EVENT_WHEEL;
pub const event_key: EventType = c.TACTUS_EVENT_KEY;

pub const event_flag_synthetic = c.TACTUS_EVENT_FLAG_SYNTHETIC;
pub const cap_mouse = c.TACTUS_CAP_MOUSE;
pub const cap_keyboard = c.TACTUS_CAP_KEYBOARD;
pub const cap_wheel = c.TACTUS_CAP_WHEEL;
pub const cap_raw_motion = c.TACTUS_CAP_RAW_MOTION;

pub const version_major: u32 = c.TACTUS_VERSION_MAJOR;
pub const version_minor: u32 = c.TACTUS_VERSION_MINOR;
pub const version_patch: u32 = c.TACTUS_VERSION_PATCH;
pub const version_string: []const u8 = c.TACTUS_VERSION_STRING;

pub const key_unknown: Key = c.TACTUS_KEY_UNKNOWN;
pub const key_a: Key = c.TACTUS_KEY_A;
pub const key_b: Key = c.TACTUS_KEY_B;
pub const key_c: Key = c.TACTUS_KEY_C;
pub const key_d: Key = c.TACTUS_KEY_D;
pub const key_e: Key = c.TACTUS_KEY_E;
pub const key_f: Key = c.TACTUS_KEY_F;
pub const key_g: Key = c.TACTUS_KEY_G;
pub const key_h: Key = c.TACTUS_KEY_H;
pub const key_i: Key = c.TACTUS_KEY_I;
pub const key_j: Key = c.TACTUS_KEY_J;
pub const key_k: Key = c.TACTUS_KEY_K;
pub const key_l: Key = c.TACTUS_KEY_L;
pub const key_m: Key = c.TACTUS_KEY_M;
pub const key_n: Key = c.TACTUS_KEY_N;
pub const key_o: Key = c.TACTUS_KEY_O;
pub const key_p: Key = c.TACTUS_KEY_P;
pub const key_q: Key = c.TACTUS_KEY_Q;
pub const key_r: Key = c.TACTUS_KEY_R;
pub const key_s: Key = c.TACTUS_KEY_S;
pub const key_t: Key = c.TACTUS_KEY_T;
pub const key_u: Key = c.TACTUS_KEY_U;
pub const key_v: Key = c.TACTUS_KEY_V;
pub const key_w: Key = c.TACTUS_KEY_W;
pub const key_x: Key = c.TACTUS_KEY_X;
pub const key_y: Key = c.TACTUS_KEY_Y;
pub const key_z: Key = c.TACTUS_KEY_Z;
pub const key_0: Key = c.TACTUS_KEY_0;
pub const key_1: Key = c.TACTUS_KEY_1;
pub const key_2: Key = c.TACTUS_KEY_2;
pub const key_3: Key = c.TACTUS_KEY_3;
pub const key_4: Key = c.TACTUS_KEY_4;
pub const key_5: Key = c.TACTUS_KEY_5;
pub const key_6: Key = c.TACTUS_KEY_6;
pub const key_7: Key = c.TACTUS_KEY_7;
pub const key_8: Key = c.TACTUS_KEY_8;
pub const key_9: Key = c.TACTUS_KEY_9;
pub const key_f1: Key = c.TACTUS_KEY_F1;
pub const key_f2: Key = c.TACTUS_KEY_F2;
pub const key_f3: Key = c.TACTUS_KEY_F3;
pub const key_f4: Key = c.TACTUS_KEY_F4;
pub const key_f5: Key = c.TACTUS_KEY_F5;
pub const key_f6: Key = c.TACTUS_KEY_F6;
pub const key_f7: Key = c.TACTUS_KEY_F7;
pub const key_f8: Key = c.TACTUS_KEY_F8;
pub const key_f9: Key = c.TACTUS_KEY_F9;
pub const key_f10: Key = c.TACTUS_KEY_F10;
pub const key_f11: Key = c.TACTUS_KEY_F11;
pub const key_f12: Key = c.TACTUS_KEY_F12;
pub const key_escape: Key = c.TACTUS_KEY_ESCAPE;
pub const key_tab: Key = c.TACTUS_KEY_TAB;
pub const key_caps_lock: Key = c.TACTUS_KEY_CAPS_LOCK;
pub const key_backspace: Key = c.TACTUS_KEY_BACKSPACE;
pub const key_enter: Key = c.TACTUS_KEY_ENTER;
pub const key_space: Key = c.TACTUS_KEY_SPACE;
pub const key_left_shift: Key = c.TACTUS_KEY_LEFT_SHIFT;
pub const key_right_shift: Key = c.TACTUS_KEY_RIGHT_SHIFT;
pub const key_left_control: Key = c.TACTUS_KEY_LEFT_CONTROL;
pub const key_right_control: Key = c.TACTUS_KEY_RIGHT_CONTROL;
pub const key_left_alt: Key = c.TACTUS_KEY_LEFT_ALT;
pub const key_right_alt: Key = c.TACTUS_KEY_RIGHT_ALT;
pub const key_left_super: Key = c.TACTUS_KEY_LEFT_SUPER;
pub const key_right_super: Key = c.TACTUS_KEY_RIGHT_SUPER;
pub const key_minus: Key = c.TACTUS_KEY_MINUS;
pub const key_equal: Key = c.TACTUS_KEY_EQUAL;
pub const key_left_bracket: Key = c.TACTUS_KEY_LEFT_BRACKET;
pub const key_right_bracket: Key = c.TACTUS_KEY_RIGHT_BRACKET;
pub const key_backslash: Key = c.TACTUS_KEY_BACKSLASH;
pub const key_semicolon: Key = c.TACTUS_KEY_SEMICOLON;
pub const key_apostrophe: Key = c.TACTUS_KEY_APOSTROPHE;
pub const key_grave: Key = c.TACTUS_KEY_GRAVE;
pub const key_comma: Key = c.TACTUS_KEY_COMMA;
pub const key_period: Key = c.TACTUS_KEY_PERIOD;
pub const key_slash: Key = c.TACTUS_KEY_SLASH;
pub const key_insert: Key = c.TACTUS_KEY_INSERT;
pub const key_delete: Key = c.TACTUS_KEY_DELETE;
pub const key_home: Key = c.TACTUS_KEY_HOME;
pub const key_end: Key = c.TACTUS_KEY_END;
pub const key_page_up: Key = c.TACTUS_KEY_PAGE_UP;
pub const key_page_down: Key = c.TACTUS_KEY_PAGE_DOWN;
pub const key_up: Key = c.TACTUS_KEY_UP;
pub const key_down: Key = c.TACTUS_KEY_DOWN;
pub const key_left: Key = c.TACTUS_KEY_LEFT;
pub const key_right: Key = c.TACTUS_KEY_RIGHT;
pub const key_kp_0: Key = c.TACTUS_KEY_KP_0;
pub const key_kp_1: Key = c.TACTUS_KEY_KP_1;
pub const key_kp_2: Key = c.TACTUS_KEY_KP_2;
pub const key_kp_3: Key = c.TACTUS_KEY_KP_3;
pub const key_kp_4: Key = c.TACTUS_KEY_KP_4;
pub const key_kp_5: Key = c.TACTUS_KEY_KP_5;
pub const key_kp_6: Key = c.TACTUS_KEY_KP_6;
pub const key_kp_7: Key = c.TACTUS_KEY_KP_7;
pub const key_kp_8: Key = c.TACTUS_KEY_KP_8;
pub const key_kp_9: Key = c.TACTUS_KEY_KP_9;
pub const key_kp_decimal: Key = c.TACTUS_KEY_KP_DECIMAL;
pub const key_kp_divide: Key = c.TACTUS_KEY_KP_DIVIDE;
pub const key_kp_multiply: Key = c.TACTUS_KEY_KP_MULTIPLY;
pub const key_kp_subtract: Key = c.TACTUS_KEY_KP_SUBTRACT;
pub const key_kp_add: Key = c.TACTUS_KEY_KP_ADD;
pub const key_kp_enter: Key = c.TACTUS_KEY_KP_ENTER;
pub const key_num_lock: Key = c.TACTUS_KEY_NUM_LOCK;
pub const key_print_screen: Key = c.TACTUS_KEY_PRINT_SCREEN;
pub const key_scroll_lock: Key = c.TACTUS_KEY_SCROLL_LOCK;
pub const key_pause: Key = c.TACTUS_KEY_PAUSE;
pub const key_menu: Key = c.TACTUS_KEY_MENU;
pub const key_mouse_left: Key = c.TACTUS_KEY_MOUSE_LEFT;
pub const key_mouse_right: Key = c.TACTUS_KEY_MOUSE_RIGHT;
pub const key_mouse_middle: Key = c.TACTUS_KEY_MOUSE_MIDDLE;
pub const key_mouse_back: Key = c.TACTUS_KEY_MOUSE_BACK;
pub const key_mouse_forward: Key = c.TACTUS_KEY_MOUSE_FORWARD;
pub const key_count: Key = c.TACTUS_KEY_COUNT;

/// Stable uppercase key/button name, e.g. "W", "F1", "MOUSE_LEFT".
pub fn keyName(key: Key) []const u8 {
    return std.mem.span(c.tactus_key_name(key));
}

pub fn eventIsDown(event: *const Event) bool {
    return c.tactus_event_is_down(event) != 0;
}

pub fn eventIsUp(event: *const Event) bool {
    return c.tactus_event_is_up(event) != 0;
}

pub fn eventIsSynthetic(event: *const Event) bool {
    return c.tactus_event_is_synthetic(event) != 0;
}

/// Create and start an input handle. Returns null for invalid/unsupported
/// explicit backend requests or allocation/thread-start failure.
pub fn create(requested: Backend) ?*Handle {
    return c.tactus_create(requested);
}

pub fn destroy(input: *Handle) void {
    c.tactus_destroy(input);
}

/// Immutable capabilities; valid until `destroy`.
pub fn capabilities(input: *const Handle) *const Capabilities {
    return c.tactus_capabilities_get(input).?;
}

/// Update focus/capture gating from the main/window thread.
pub fn setCapture(input: *Handle, focused: bool, captured: bool) bool {
    return c.tactus_set_capture(input, @intFromBool(focused), @intFromBool(captured)) == 0;
}

/// Drain queued events in timestamp order. Single consumer only.
pub fn drain(input: *Handle, out: []Event) usize {
    if (out.len == 0) return 0;
    return c.tactus_drain(input, out.ptr, out.len);
}

pub fn droppedCount(input: *const Handle) u64 {
    return c.tactus_dropped_count(input);
}

/// Monotonic nanosecond clock shared by all event timestamps.
pub fn nowNs() u64 {
    return c.tactus_now_ns();
}
