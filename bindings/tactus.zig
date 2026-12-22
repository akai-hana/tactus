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

pub const event_mouse_motion: EventType = c.TACTUS_EVENT_MOUSE_MOTION;
pub const event_mouse_button: EventType = c.TACTUS_EVENT_MOUSE_BUTTON;
pub const event_wheel: EventType = c.TACTUS_EVENT_WHEEL;
pub const event_key: EventType = c.TACTUS_EVENT_KEY;

pub const event_flag_synthetic = c.TACTUS_EVENT_FLAG_SYNTHETIC;
pub const cap_mouse = c.TACTUS_CAP_MOUSE;
pub const cap_keyboard = c.TACTUS_CAP_KEYBOARD;
pub const cap_wheel = c.TACTUS_CAP_WHEEL;
pub const cap_raw_motion = c.TACTUS_CAP_RAW_MOTION;

pub const key_unknown: Key = c.TACTUS_KEY_UNKNOWN;
pub const key_count: Key = c.TACTUS_KEY_COUNT;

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
