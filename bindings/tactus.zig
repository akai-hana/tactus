// SPDX-License-Identifier: MPL-2.0
//! Thin Zig binding for Tactus.
//!
//! The C library is compiled as part of this module; consumers also need libc
//! (and the platform raw-input libraries pulled in by the module's build).

const std = @import("std");

pub const c = @import("tactus_c");

pub const Handle = c.tact;
pub const Backend = c.tact_backend;
pub const EventType = c.tact_event_type;
pub const Event = c.tact_event;
pub const EventData = c.tact_event_data;
pub const ContactPhase = c.tact_contact_phase;
pub const ContactTool = c.tact_contact_tool;
pub const ContactEvent = c.tact_contact_event;
pub const GestureKind = c.tact_gesture_kind;
pub const GesturePhase = c.tact_gesture_phase;
pub const GestureEvent = c.tact_gesture_event;
pub const OutputKind = c.tact_output_kind;
pub const OutputInfo = c.tact_output_info;
pub const Capabilities = c.tact_capabilities;
pub const DeviceClass = c.tact_device_class;
pub const ControlKind = c.tact_control_kind;
pub const ControlRole = c.tact_control_role;
pub const ControlInfo = c.tact_control_info;
pub const DeviceInfo = c.tact_device_info;
pub const DeviceList = c.tact_device_list;
pub const TimestampSource = c.tact_timestamp_source;
pub const EventTime = c.tact_event_time;
pub const Statistics = c.tact_statistics;
pub const AllocFn = c.tact_alloc_fn;
pub const FreeFn = c.tact_free_fn;
pub const ClockNsFn = c.tact_clock_ns_fn;
pub const Hooks = c.tact_hooks;
pub const Config = c.tact_config;
pub const BackendOps = c.tact_backend_ops;
pub const BackendDesc = c.tact_backend_desc;
pub const Host = c.tact_host;
pub const DeviceDesc = c.tact_device_desc;
pub const ControlDesc = c.tact_control_desc;
pub const OutputDesc = c.tact_output_desc;
pub const FrameEntry = c.tact_frame_entry;
pub const SubmitTime = c.tact_submit_time;

pub const backend_none: Backend = c.TACT_BACKEND_NONE;
pub const backend_auto: Backend = c.TACT_BACKEND_AUTO;
pub const backend_x11_xi2: Backend = c.TACT_BACKEND_X11_XI2;
pub const backend_evdev: Backend = c.TACT_BACKEND_EVDEV;
pub const backend_win32: Backend = c.TACT_BACKEND_WIN32;
pub const backend_macos_hid: Backend = c.TACT_BACKEND_MACOS_HID;
pub const backend_test: Backend = c.TACT_BACKEND_TEST;
pub const backend_wayland: Backend = c.TACT_BACKEND_WAYLAND;
pub const backend_custom: Backend = c.TACT_BACKEND_CUSTOM;

pub const event_device_added: EventType = c.TACT_EVENT_DEVICE_ADDED;
pub const event_device_removed: EventType = c.TACT_EVENT_DEVICE_REMOVED;
pub const event_control: EventType = c.TACT_EVENT_CONTROL;
pub const event_axis: EventType = c.TACT_EVENT_AXIS;
pub const event_contact: EventType = c.TACT_EVENT_CONTACT;
pub const event_gesture: EventType = c.TACT_EVENT_GESTURE;
pub const event_text: EventType = c.TACT_EVENT_TEXT;

pub const event_flag_synthetic = c.TACT_EVENT_FLAG_SYNTHETIC;
pub const event_flag_resync = c.TACT_EVENT_FLAG_RESYNC;

pub const timestamp_source_receipt: TimestampSource = c.TACT_TIMESTAMP_RECEIPT;
pub const timestamp_source_os_server: TimestampSource = c.TACT_TIMESTAMP_OS_SERVER;
pub const timestamp_source_kernel: TimestampSource = c.TACT_TIMESTAMP_KERNEL;
pub const timestamp_source_hardware: TimestampSource = c.TACT_TIMESTAMP_HARDWARE;

pub const feature_hotplug = c.TACT_FEATURE_HOTPLUG;
pub const feature_state_query = c.TACT_FEATURE_STATE_QUERY;
pub const feature_contacts = c.TACT_FEATURE_CONTACTS;
pub const feature_gestures = c.TACT_FEATURE_GESTURES;
pub const feature_text = c.TACT_FEATURE_TEXT;
pub const feature_output = c.TACT_FEATURE_OUTPUT;
pub const feature_frame_grouping = c.TACT_FEATURE_FRAME_GROUPING;
pub const feature_gamepad = c.TACT_FEATURE_GAMEPAD;
pub const feature_active_layout_text = c.TACT_FEATURE_ACTIVE_LAYOUT_TEXT;
pub const feature_output_led = c.TACT_FEATURE_OUTPUT_LED;
pub const feature_output_rumble = c.TACT_FEATURE_OUTPUT_RUMBLE;
pub const feature_output_report = c.TACT_FEATURE_OUTPUT_REPORT;

pub const version_major: u32 = c.TACT_VERSION_MAJOR;
pub const version_minor: u32 = c.TACT_VERSION_MINOR;
pub const version_patch: u32 = c.TACT_VERSION_PATCH;
pub const version_string: []const u8 = c.TACT_VERSION_STRING;

pub const device_class_none: DeviceClass = c.TACT_DEVICE_CLASS_NONE;
pub const device_class_keyboard = c.TACT_DEVICE_CLASS_KEYBOARD;
pub const device_class_pointer = c.TACT_DEVICE_CLASS_POINTER;
pub const device_class_gamepad = c.TACT_DEVICE_CLASS_GAMEPAD;
pub const device_class_joystick = c.TACT_DEVICE_CLASS_JOYSTICK;
pub const device_class_multi_axis = c.TACT_DEVICE_CLASS_MULTI_AXIS;
pub const device_class_tablet = c.TACT_DEVICE_CLASS_TABLET;
pub const device_class_media = c.TACT_DEVICE_CLASS_MEDIA;
pub const device_class_switch = c.TACT_DEVICE_CLASS_SWITCH;
pub const device_class_other = c.TACT_DEVICE_CLASS_OTHER;

pub const control_kind_button: ControlKind = c.TACT_CONTROL_KIND_BUTTON;
pub const control_kind_switch: ControlKind = c.TACT_CONTROL_KIND_SWITCH;
pub const control_kind_hat: ControlKind = c.TACT_CONTROL_KIND_HAT;
pub const control_kind_relative_axis = c.TACT_CONTROL_KIND_RELATIVE_AXIS;
pub const control_kind_absolute_axis = c.TACT_CONTROL_KIND_ABSOLUTE_AXIS;

pub const control_flag_value_valid = c.TACT_CONTROL_FLAG_VALUE_VALID;
pub const control_flag_bipolar = c.TACT_CONTROL_FLAG_BIPOLAR;
pub const axis_full_scale: i32 = c.TACT_AXIS_FULL_SCALE;

pub const role_none: ControlRole = c.TACT_ROLE_NONE;

pub const role_pointer_button_left: ControlRole = c.TACT_ROLE_POINTER_BUTTON_LEFT;
pub const role_pointer_button_right: ControlRole = c.TACT_ROLE_POINTER_BUTTON_RIGHT;
pub const role_pointer_button_middle: ControlRole = c.TACT_ROLE_POINTER_BUTTON_MIDDLE;
pub const role_pointer_button_back: ControlRole = c.TACT_ROLE_POINTER_BUTTON_BACK;
pub const role_pointer_button_forward: ControlRole = c.TACT_ROLE_POINTER_BUTTON_FORWARD;
pub const role_pointer_x: ControlRole = c.TACT_ROLE_POINTER_X;
pub const role_pointer_y: ControlRole = c.TACT_ROLE_POINTER_Y;
pub const role_wheel_x: ControlRole = c.TACT_ROLE_WHEEL_X;
pub const role_wheel_y: ControlRole = c.TACT_ROLE_WHEEL_Y;

pub const role_key_a: ControlRole = c.TACT_ROLE_KEY_A;
pub const role_key_b: ControlRole = c.TACT_ROLE_KEY_B;
pub const role_key_c: ControlRole = c.TACT_ROLE_KEY_C;
pub const role_key_d: ControlRole = c.TACT_ROLE_KEY_D;
pub const role_key_e: ControlRole = c.TACT_ROLE_KEY_E;
pub const role_key_f: ControlRole = c.TACT_ROLE_KEY_F;
pub const role_key_g: ControlRole = c.TACT_ROLE_KEY_G;
pub const role_key_h: ControlRole = c.TACT_ROLE_KEY_H;
pub const role_key_i: ControlRole = c.TACT_ROLE_KEY_I;
pub const role_key_j: ControlRole = c.TACT_ROLE_KEY_J;
pub const role_key_k: ControlRole = c.TACT_ROLE_KEY_K;
pub const role_key_l: ControlRole = c.TACT_ROLE_KEY_L;
pub const role_key_m: ControlRole = c.TACT_ROLE_KEY_M;
pub const role_key_n: ControlRole = c.TACT_ROLE_KEY_N;
pub const role_key_o: ControlRole = c.TACT_ROLE_KEY_O;
pub const role_key_p: ControlRole = c.TACT_ROLE_KEY_P;
pub const role_key_q: ControlRole = c.TACT_ROLE_KEY_Q;
pub const role_key_r: ControlRole = c.TACT_ROLE_KEY_R;
pub const role_key_s: ControlRole = c.TACT_ROLE_KEY_S;
pub const role_key_t: ControlRole = c.TACT_ROLE_KEY_T;
pub const role_key_u: ControlRole = c.TACT_ROLE_KEY_U;
pub const role_key_v: ControlRole = c.TACT_ROLE_KEY_V;
pub const role_key_w: ControlRole = c.TACT_ROLE_KEY_W;
pub const role_key_x: ControlRole = c.TACT_ROLE_KEY_X;
pub const role_key_y: ControlRole = c.TACT_ROLE_KEY_Y;
pub const role_key_z: ControlRole = c.TACT_ROLE_KEY_Z;

pub const role_key_0: ControlRole = c.TACT_ROLE_KEY_0;
pub const role_key_1: ControlRole = c.TACT_ROLE_KEY_1;
pub const role_key_2: ControlRole = c.TACT_ROLE_KEY_2;
pub const role_key_3: ControlRole = c.TACT_ROLE_KEY_3;
pub const role_key_4: ControlRole = c.TACT_ROLE_KEY_4;
pub const role_key_5: ControlRole = c.TACT_ROLE_KEY_5;
pub const role_key_6: ControlRole = c.TACT_ROLE_KEY_6;
pub const role_key_7: ControlRole = c.TACT_ROLE_KEY_7;
pub const role_key_8: ControlRole = c.TACT_ROLE_KEY_8;
pub const role_key_9: ControlRole = c.TACT_ROLE_KEY_9;

pub const role_key_f1: ControlRole = c.TACT_ROLE_KEY_F1;
pub const role_key_f2: ControlRole = c.TACT_ROLE_KEY_F2;
pub const role_key_f3: ControlRole = c.TACT_ROLE_KEY_F3;
pub const role_key_f4: ControlRole = c.TACT_ROLE_KEY_F4;
pub const role_key_f5: ControlRole = c.TACT_ROLE_KEY_F5;
pub const role_key_f6: ControlRole = c.TACT_ROLE_KEY_F6;
pub const role_key_f7: ControlRole = c.TACT_ROLE_KEY_F7;
pub const role_key_f8: ControlRole = c.TACT_ROLE_KEY_F8;
pub const role_key_f9: ControlRole = c.TACT_ROLE_KEY_F9;
pub const role_key_f10: ControlRole = c.TACT_ROLE_KEY_F10;
pub const role_key_f11: ControlRole = c.TACT_ROLE_KEY_F11;
pub const role_key_f12: ControlRole = c.TACT_ROLE_KEY_F12;

pub const role_key_escape: ControlRole = c.TACT_ROLE_KEY_ESCAPE;
pub const role_key_tab: ControlRole = c.TACT_ROLE_KEY_TAB;
pub const role_key_caps_lock: ControlRole = c.TACT_ROLE_KEY_CAPS_LOCK;
pub const role_key_backspace: ControlRole = c.TACT_ROLE_KEY_BACKSPACE;
pub const role_key_enter: ControlRole = c.TACT_ROLE_KEY_ENTER;
pub const role_key_space: ControlRole = c.TACT_ROLE_KEY_SPACE;
pub const role_key_left_shift: ControlRole = c.TACT_ROLE_KEY_LEFT_SHIFT;
pub const role_key_right_shift: ControlRole = c.TACT_ROLE_KEY_RIGHT_SHIFT;
pub const role_key_left_control: ControlRole = c.TACT_ROLE_KEY_LEFT_CONTROL;
pub const role_key_right_control: ControlRole = c.TACT_ROLE_KEY_RIGHT_CONTROL;
pub const role_key_left_alt: ControlRole = c.TACT_ROLE_KEY_LEFT_ALT;
pub const role_key_right_alt: ControlRole = c.TACT_ROLE_KEY_RIGHT_ALT;
pub const role_key_left_super: ControlRole = c.TACT_ROLE_KEY_LEFT_SUPER;
pub const role_key_right_super: ControlRole = c.TACT_ROLE_KEY_RIGHT_SUPER;
pub const role_key_minus: ControlRole = c.TACT_ROLE_KEY_MINUS;
pub const role_key_equal: ControlRole = c.TACT_ROLE_KEY_EQUAL;
pub const role_key_left_bracket: ControlRole = c.TACT_ROLE_KEY_LEFT_BRACKET;
pub const role_key_right_bracket: ControlRole = c.TACT_ROLE_KEY_RIGHT_BRACKET;
pub const role_key_backslash: ControlRole = c.TACT_ROLE_KEY_BACKSLASH;
pub const role_key_semicolon: ControlRole = c.TACT_ROLE_KEY_SEMICOLON;
pub const role_key_apostrophe: ControlRole = c.TACT_ROLE_KEY_APOSTROPHE;
pub const role_key_grave: ControlRole = c.TACT_ROLE_KEY_GRAVE;
pub const role_key_comma: ControlRole = c.TACT_ROLE_KEY_COMMA;
pub const role_key_period: ControlRole = c.TACT_ROLE_KEY_PERIOD;
pub const role_key_slash: ControlRole = c.TACT_ROLE_KEY_SLASH;
pub const role_key_insert: ControlRole = c.TACT_ROLE_KEY_INSERT;
pub const role_key_delete: ControlRole = c.TACT_ROLE_KEY_DELETE;
pub const role_key_home: ControlRole = c.TACT_ROLE_KEY_HOME;
pub const role_key_end: ControlRole = c.TACT_ROLE_KEY_END;
pub const role_key_page_up: ControlRole = c.TACT_ROLE_KEY_PAGE_UP;
pub const role_key_page_down: ControlRole = c.TACT_ROLE_KEY_PAGE_DOWN;
pub const role_key_up: ControlRole = c.TACT_ROLE_KEY_UP;
pub const role_key_down: ControlRole = c.TACT_ROLE_KEY_DOWN;
pub const role_key_left: ControlRole = c.TACT_ROLE_KEY_LEFT;
pub const role_key_right: ControlRole = c.TACT_ROLE_KEY_RIGHT;

pub const role_key_kp_0: ControlRole = c.TACT_ROLE_KEY_KP_0;
pub const role_key_kp_1: ControlRole = c.TACT_ROLE_KEY_KP_1;
pub const role_key_kp_2: ControlRole = c.TACT_ROLE_KEY_KP_2;
pub const role_key_kp_3: ControlRole = c.TACT_ROLE_KEY_KP_3;
pub const role_key_kp_4: ControlRole = c.TACT_ROLE_KEY_KP_4;
pub const role_key_kp_5: ControlRole = c.TACT_ROLE_KEY_KP_5;
pub const role_key_kp_6: ControlRole = c.TACT_ROLE_KEY_KP_6;
pub const role_key_kp_7: ControlRole = c.TACT_ROLE_KEY_KP_7;
pub const role_key_kp_8: ControlRole = c.TACT_ROLE_KEY_KP_8;
pub const role_key_kp_9: ControlRole = c.TACT_ROLE_KEY_KP_9;
pub const role_key_kp_decimal: ControlRole = c.TACT_ROLE_KEY_KP_DECIMAL;
pub const role_key_kp_divide: ControlRole = c.TACT_ROLE_KEY_KP_DIVIDE;
pub const role_key_kp_multiply: ControlRole = c.TACT_ROLE_KEY_KP_MULTIPLY;
pub const role_key_kp_subtract: ControlRole = c.TACT_ROLE_KEY_KP_SUBTRACT;
pub const role_key_kp_add: ControlRole = c.TACT_ROLE_KEY_KP_ADD;
pub const role_key_kp_enter: ControlRole = c.TACT_ROLE_KEY_KP_ENTER;
pub const role_key_num_lock: ControlRole = c.TACT_ROLE_KEY_NUM_LOCK;
pub const role_key_print_screen: ControlRole = c.TACT_ROLE_KEY_PRINT_SCREEN;
pub const role_key_scroll_lock: ControlRole = c.TACT_ROLE_KEY_SCROLL_LOCK;
pub const role_key_pause: ControlRole = c.TACT_ROLE_KEY_PAUSE;
pub const role_key_menu: ControlRole = c.TACT_ROLE_KEY_MENU;

pub const role_gamepad_south: ControlRole = c.TACT_ROLE_GAMEPAD_SOUTH;
pub const role_gamepad_east: ControlRole = c.TACT_ROLE_GAMEPAD_EAST;
pub const role_gamepad_west: ControlRole = c.TACT_ROLE_GAMEPAD_WEST;
pub const role_gamepad_north: ControlRole = c.TACT_ROLE_GAMEPAD_NORTH;
pub const role_gamepad_dpad_up: ControlRole = c.TACT_ROLE_GAMEPAD_DPAD_UP;
pub const role_gamepad_dpad_down: ControlRole = c.TACT_ROLE_GAMEPAD_DPAD_DOWN;
pub const role_gamepad_dpad_left: ControlRole = c.TACT_ROLE_GAMEPAD_DPAD_LEFT;
pub const role_gamepad_dpad_right: ControlRole = c.TACT_ROLE_GAMEPAD_DPAD_RIGHT;
pub const role_gamepad_left_shoulder: ControlRole = c.TACT_ROLE_GAMEPAD_LEFT_SHOULDER;
pub const role_gamepad_right_shoulder: ControlRole = c.TACT_ROLE_GAMEPAD_RIGHT_SHOULDER;
pub const role_gamepad_left_trigger: ControlRole = c.TACT_ROLE_GAMEPAD_LEFT_TRIGGER;
pub const role_gamepad_right_trigger: ControlRole = c.TACT_ROLE_GAMEPAD_RIGHT_TRIGGER;
pub const role_gamepad_left_stick_x: ControlRole = c.TACT_ROLE_GAMEPAD_LEFT_STICK_X;
pub const role_gamepad_left_stick_y: ControlRole = c.TACT_ROLE_GAMEPAD_LEFT_STICK_Y;
pub const role_gamepad_left_stick_button: ControlRole = c.TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON;
pub const role_gamepad_right_stick_x: ControlRole = c.TACT_ROLE_GAMEPAD_RIGHT_STICK_X;
pub const role_gamepad_right_stick_y: ControlRole = c.TACT_ROLE_GAMEPAD_RIGHT_STICK_Y;
pub const role_gamepad_right_stick_button: ControlRole = c.TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON;
pub const role_gamepad_start: ControlRole = c.TACT_ROLE_GAMEPAD_START;
pub const role_gamepad_select: ControlRole = c.TACT_ROLE_GAMEPAD_SELECT;
pub const role_gamepad_home: ControlRole = c.TACT_ROLE_GAMEPAD_HOME;

pub const role_joystick_x: ControlRole = c.TACT_ROLE_JOYSTICK_X;
pub const role_joystick_y: ControlRole = c.TACT_ROLE_JOYSTICK_Y;
pub const role_joystick_z: ControlRole = c.TACT_ROLE_JOYSTICK_Z;
pub const role_joystick_rx: ControlRole = c.TACT_ROLE_JOYSTICK_RX;
pub const role_joystick_ry: ControlRole = c.TACT_ROLE_JOYSTICK_RY;
pub const role_joystick_rz: ControlRole = c.TACT_ROLE_JOYSTICK_RZ;
pub const role_joystick_slider: ControlRole = c.TACT_ROLE_JOYSTICK_SLIDER;
pub const role_joystick_dial: ControlRole = c.TACT_ROLE_JOYSTICK_DIAL;
pub const role_joystick_wheel: ControlRole = c.TACT_ROLE_JOYSTICK_WHEEL;

pub const role_media_play_pause: ControlRole = c.TACT_ROLE_MEDIA_PLAY_PAUSE;
pub const role_media_stop: ControlRole = c.TACT_ROLE_MEDIA_STOP;
pub const role_media_next: ControlRole = c.TACT_ROLE_MEDIA_NEXT;
pub const role_media_previous: ControlRole = c.TACT_ROLE_MEDIA_PREVIOUS;
pub const role_media_volume_up: ControlRole = c.TACT_ROLE_MEDIA_VOLUME_UP;
pub const role_media_volume_down: ControlRole = c.TACT_ROLE_MEDIA_VOLUME_DOWN;
pub const role_media_mute: ControlRole = c.TACT_ROLE_MEDIA_MUTE;

pub const role_switch_lid: ControlRole = c.TACT_ROLE_SWITCH_LID;
pub const role_switch_tablet_mode: ControlRole = c.TACT_ROLE_SWITCH_TABLET_MODE;

pub const contact_phase_begin: ContactPhase = c.TACT_CONTACT_PHASE_BEGIN;
pub const contact_phase_update: ContactPhase = c.TACT_CONTACT_PHASE_UPDATE;
pub const contact_phase_end: ContactPhase = c.TACT_CONTACT_PHASE_END;
pub const contact_phase_cancel: ContactPhase = c.TACT_CONTACT_PHASE_CANCEL;

pub const contact_tool_unknown: ContactTool = c.TACT_CONTACT_TOOL_UNKNOWN;
pub const contact_tool_finger: ContactTool = c.TACT_CONTACT_TOOL_FINGER;
pub const contact_tool_pen: ContactTool = c.TACT_CONTACT_TOOL_PEN;
pub const contact_tool_eraser: ContactTool = c.TACT_CONTACT_TOOL_ERASER;
pub const contact_tool_palm: ContactTool = c.TACT_CONTACT_TOOL_PALM;

pub const gesture_none: GestureKind = c.TACT_GESTURE_NONE;
pub const gesture_tap: GestureKind = c.TACT_GESTURE_TAP;
pub const gesture_double_tap: GestureKind = c.TACT_GESTURE_DOUBLE_TAP;
pub const gesture_hold: GestureKind = c.TACT_GESTURE_HOLD;
pub const gesture_swipe: GestureKind = c.TACT_GESTURE_SWIPE;
pub const gesture_pinch: GestureKind = c.TACT_GESTURE_PINCH;
pub const gesture_rotate: GestureKind = c.TACT_GESTURE_ROTATE;

pub const gesture_phase_begin: GesturePhase = c.TACT_GESTURE_PHASE_BEGIN;
pub const gesture_phase_update: GesturePhase = c.TACT_GESTURE_PHASE_UPDATE;
pub const gesture_phase_end: GesturePhase = c.TACT_GESTURE_PHASE_END;
pub const gesture_phase_cancel: GesturePhase = c.TACT_GESTURE_PHASE_CANCEL;

pub const output_kind_none: OutputKind = c.TACT_OUTPUT_KIND_NONE;
pub const output_kind_rumble: OutputKind = c.TACT_OUTPUT_KIND_RUMBLE;
pub const output_kind_led: OutputKind = c.TACT_OUTPUT_KIND_LED;
pub const output_kind_feature_report: OutputKind = c.TACT_OUTPUT_KIND_FEATURE_REPORT;
pub const output_kind_output_report: OutputKind = c.TACT_OUTPUT_KIND_OUTPUT_REPORT;

pub fn eventIsDeviceAdded(event: *const Event) bool {
    return c.tact_event_is_device_added(event) != 0;
}

pub fn eventIsDeviceRemoved(event: *const Event) bool {
    return c.tact_event_is_device_removed(event) != 0;
}

pub fn eventIsControl(event: *const Event) bool {
    return c.tact_event_is_control(event) != 0;
}

pub fn eventIsAxis(event: *const Event) bool {
    return c.tact_event_is_axis(event) != 0;
}

pub fn eventIsSynthetic(event: *const Event) bool {
    return c.tact_event_is_synthetic(event) != 0;
}

pub fn eventIsResync(event: *const Event) bool {
    return c.tact_event_is_resync(event) != 0;
}

pub fn eventIsContact(event: *const Event) bool {
    return c.tact_event_is_contact(event) != 0;
}

pub fn eventIsGesture(event: *const Event) bool {
    return c.tact_event_is_gesture(event) != 0;
}

pub fn eventIsText(event: *const Event) bool {
    return c.tact_event_is_text(event) != 0;
}

/// Default handle configuration (AUTO backend, default ring capacity).
pub fn configDefault() Config {
    return c.tact_config_default();
}

/// Open and start a handle from configuration. Returns null on failure.
pub fn open(config: ?*const Config) ?*Handle {
    return c.tact_open(config);
}

/// Open a handle selecting one backend with the default configuration.
pub fn create(requested: Backend) ?*Handle {
    var config = configDefault();
    config.backend = requested;
    return open(&config);
}

/// Open a handle and receive a NUL-terminated diagnosis on failure.
pub fn createWithError(requested: Backend, error_buf: []u8) ?*Handle {
    var config = configDefault();
    config.backend = requested;
    if (error_buf.len > 0) {
        config.@"error" = @ptrCast(error_buf.ptr);
        config.error_capacity = error_buf.len;
    }
    return open(&config);
}

/// Register an out-of-tree backend descriptor defined with <tactus_backend.h>.
pub fn registerBackend(desc: *const BackendDesc) bool {
    return c.tact_register_backend(desc) == 0;
}

pub fn unregisterBackend(name: [*:0]const u8) bool {
    return c.tact_unregister_backend(name) == 0;
}

/// Open a handle by registered custom backend name.
pub fn createRegistered(name: [*:0]const u8, error_buf: []u8) ?*Handle {
    var config = configDefault();
    config.backend = backend_custom;
    config.registered_name = name;
    if (error_buf.len > 0) {
        config.@"error" = @ptrCast(error_buf.ptr);
        config.error_capacity = error_buf.len;
    }
    return open(&config);
}

/// Feature bits present in a loaded device snapshot.
pub fn deviceFeatures(device: *const DeviceInfo) u32 {
    return c.tact_device_features_get(device);
}

/// Try explicit backends in order, falling back on initialization failure.
/// Empty lists use normal AUTO selection.
pub fn createPreferred(candidates: []const Backend) ?*Handle {
    var config = configDefault();
    if (candidates.len > 0) {
        config.preferred = candidates.ptr;
        config.preferred_count = candidates.len;
    }
    return open(&config);
}

/// Stop and release a handle.
pub fn close(input: *Handle) void {
    c.tact_close(input);
}

/// Immutable capabilities; valid until `close`.
pub fn capabilities(input: *const Handle) *const Capabilities {
    return c.tact_capabilities_get(input).?;
}

/// Update focus/capture gating from the main/window thread.
pub fn setCapture(input: *Handle, focused: bool, captured: bool) bool {
    return c.tact_set_capture(input, @intFromBool(focused), @intFromBool(captured)) == 0;
}

/// Drain queued events in timestamp order. Single consumer only.
pub fn drain(input: *Handle, out: []Event) usize {
    if (out.len == 0) return 0;
    return c.tact_drain(input, out.ptr, out.len);
}

/// Pop at most one event. Returns null when the ring is empty.
pub fn pollEvent(input: *Handle) ?Event {
    var event: Event = undefined;
    if (c.tact_poll_event(input, &event) != 1) return null;
    return event;
}

/// Wait for and consume one event from a caller-driven handle. timeout_ms
/// negative waits indefinitely, 0 polls, positive bounds the wait. Returns null
/// on timeout/wake/NONE or invalid/non-caller-driven handles.
pub fn waitEvent(input: *Handle, timeout_ms: i32) ?Event {
    var event: Event = undefined;
    if (c.tact_wait_event(input, &event, timeout_ms) != 1) return null;
    return event;
}

/// Drain events and parallel timestamp metadata in the same order.
pub fn drainTimed(input: *Handle, out: []Event, time: []EventTime) usize {
    if (out.len == 0 or time.len == 0) return 0;
    const capacity = @min(out.len, time.len);
    return c.tact_drain_timed(input, out.ptr, time.ptr, capacity);
}

/// Snapshot ring and timestamp telemetry. Returns null on invalid arguments.
pub fn statistics(input: *const Handle) ?Statistics {
    var stats: Statistics = undefined;
    if (c.tact_statistics_get(input, &stats) != 0) return null;
    return stats;
}

/// Monotonic nanosecond clock shared by all event timestamps.
pub fn nowNs() u64 {
    return c.tact_now_ns();
}

/// Load an owned snapshot of connected devices and their metadata.
pub fn loadDevices(input: *const Handle) ?*DeviceList {
    return c.tact_load_devices(input);
}

pub fn unloadDevices(devices: *DeviceList) void {
    c.tact_unload_devices(devices);
}

pub fn findDevice(devices: *const DeviceList, device_id: u32) ?*const DeviceInfo {
    return c.tact_find_device(devices, device_id);
}

pub fn findControl(device: *const DeviceInfo, control_id: u32) ?*const ControlInfo {
    return c.tact_find_control(device, control_id);
}

pub fn findControlByRole(device: *const DeviceInfo, role: ControlRole) ?*const ControlInfo {
    return c.tact_find_control_by_role(device, role);
}

/// Asynchronous LED value change. Returns false if unsupported/rejected.
pub fn setOutput(input: *Handle, device_id: u32, output_id: u32, value: i32) bool {
    return c.tact_set_output(input, device_id, output_id, value) == 0;
}

/// Asynchronous best-effort rumble request.
pub fn rumble(input: *Handle, device_id: u32, low: i32, high: i32, duration_ms: u32) bool {
    return c.tact_rumble(input, device_id, low, high, duration_ms) == 0;
}

/// Send an output or feature report matching the declared size.
pub fn sendOutputReport(input: *Handle, device_id: u32, output_id: u32, data: []const u8) bool {
    if (data.len == 0) return false;
    return c.tact_send_output_report(input, device_id, output_id, @ptrCast(data.ptr), data.len) == 0;
}

/// Null-terminated device/control diagnostic strings from C metadata.
pub fn cString(text: ?[*:0]const u8) []const u8 {
    if (text) |ptr| return std.mem.span(ptr);
    return "";
}
