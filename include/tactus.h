/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus - portable raw input acquisition for real-time applications.
 *
 * Owns OS raw input, an input thread (or caller-driven event loop),
 * timestamped normalized events, a lock-free SPSC ring, device/control
 * metadata, and focus/capture gating with synthetic neutralization.
 *
 * Threading:
 *   - tact_open/close: one owner, at startup and shutdown. Backend start
 *     callbacks may run on the owning thread during tact_open().
 *   - Default handles run a dedicated input thread. Caller-driven handles
 *     (config.caller_driven != 0) run backend wait/timeout/sync/output
 *     callbacks on the owner thread, normally inside tact_wait_event(); queued
 *     events can also be drained directly with tact_drain/tact_poll_event.
 *   - tact_wait_event: caller-driven handles only, owner thread only.
 *   - tact_set_capture: one thread (usually window/main); wakes the input
 *     path on state changes. Repeating the current state is a no-op.
 *   - tact_drain, tact_poll_event, tact_drain_timed, tact_wait_event: single
 *     consumer.
 *   - tact_load_devices: any thread; returns an owned snapshot.
 *   - tact_capabilities_get, tact_statistics_get, tact_now_ns: any thread.
 *
 * Timeouts:
 *   - All timeout_ms arguments use the same convention: negative waits
 *     indefinitely, 0 polls without blocking, and positive waits up to that
 *     many milliseconds.
 *
 * Values:
 *   - timestamp_ns: best available event timestamp in monotonic nanoseconds on
 *     the handle clock (config.hooks->clock_ns when set, otherwise
 *     tact_now_ns()). Providers that have no native event timestamp use the
 *     receipt time. Use tact_drain_timed() to inspect the timestamp source,
 *     receipt time, resolution, and sequence number.
 *   - Button: 0 up, 1 down. Switch: persistent 0/1. Hat: 0 neutral, then
 *     1..8 clockwise from north (N, NE, E, SE, S, SW, W, NW).
 *   - Absolute axes: fixed-point in [-TACT_AXIS_FULL_SCALE,
 *     TACT_AXIS_FULL_SCALE] when bipolar, or [0, TACT_AXIS_FULL_SCALE]
 *     when unilateral. Bipolar axes have no deadzone applied by Tactus.
 *   - Relative axes: raw integer delta in the unit described by metadata
 *     (for example pointer counts or wheel units with 120 per detent).
 *   - Contacts: normalized coordinates/pressure in [0, TACT_AXIS_FULL_SCALE]
 *     and tilt in [-TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE].
 *   - Gestures: normalized positions/deltas use TACT_AXIS_FULL_SCALE as
 *     1.0; pinch scale uses FULL_SCALE for 1.0; rotation is millidegrees.
 *   - Text: one Unicode scalar value per event; dead-key composition is
 *     performed by the platform and IME/full composition stays with the
 *     focused application.
 *
 * Physical control roles describe physical controls, never active-layout
 * symbols.  Optional translated text is delivered as TACT_EVENT_TEXT.
 */
#ifndef TACT_H
#define TACT_H

#include <stddef.h>
#include <stdint.h>

/*
 * Symbol visibility/export macro for static and shared builds.
 * Consumers of a Windows DLL define TACT_SHARED; the library build also
 * defines TACT_BUILDING_LIBRARY. Static builds need no extra definitions.
 */
#if defined(TACT_SHARED) && defined(_WIN32)
#if defined(TACT_BUILDING_LIBRARY)
/* Export public symbols from a Windows DLL while building the library. */
#define TACT_API __declspec(dllexport)
#else
/* Import public symbols from a Windows DLL in a consumer. */
#define TACT_API __declspec(dllimport)
#endif
#elif defined(TACT_SHARED) && (defined(__GNUC__) || defined(__clang__))
/* Default visibility for ELF/Mach-O shared builds. */
#define TACT_API __attribute__((visibility("default")))
#else
/* Static/default builds require no visibility decoration. */
#define TACT_API
#endif

/* Compile-time version; keep all four in sync with the package version. */
/* Major version component. */
#define TACT_VERSION_MAJOR 3
/* Minor version component. */
#define TACT_VERSION_MINOR 0
/* Patch version component. */
#define TACT_VERSION_PATCH 0
/* Human-readable version string. */
#define TACT_VERSION_STRING "3.0.0"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque handle owning backend state, input thread, metadata, and event ring. */
typedef struct tact tact;
/* Opaque registration descriptor defined in <tactus_backend.h>. */
struct tact_backend_desc;

/* Core-owned host callback table defined in <tactus_backend.h>. */
typedef struct tact_host tact_host;
/* Public backend operation table defined in <tactus_backend.h>. */
typedef struct tact_backend_ops tact_backend_ops;

/*
 * Backend selectors. NONE creates a valid silent handle; AUTO and preferred
 * selection fall back through compiled backends and return a usable handle
 * (possibly NONE with unavailable_reason). Explicit or CUSTOM selectors return
 * NULL when initialization fails; uncompiled or invalid selectors return NULL.
 */
typedef enum tact_backend {
    TACT_BACKEND_NONE = 0,
    TACT_BACKEND_AUTO = 1,       /* request only: best available compiled backend */
    TACT_BACKEND_X11_XI2 = 2,
    TACT_BACKEND_EVDEV = 3,      /* Linux /dev/input evdev */
    TACT_BACKEND_WIN32 = 4,
    TACT_BACKEND_MACOS_HID = 5,  /* macOS IOHIDManager */
    TACT_BACKEND_TEST = 6,       /* deterministic test backend; explicit only */
    TACT_BACKEND_WAYLAND = 7,    /* Linux/Wayland via libinput */
    TACT_BACKEND_CUSTOM = 8      /* runtime-registered backend selection */
} tact_backend;

/*
 * Event kinds. DEVICE_ADDED/REMOVED are topology events (control_id 0, role
 * NONE, value 0, frame 0). CONTROL carries a discrete scalar; AXIS carries an
 * absolute or relative scalar; CONTACT/GESTURE/TEXT use event.data.
 */
typedef enum tact_event_type {
    TACT_EVENT_DEVICE_ADDED = 1,
    TACT_EVENT_DEVICE_REMOVED = 2,
    TACT_EVENT_CONTROL = 3,
    TACT_EVENT_AXIS = 4,
    TACT_EVENT_CONTACT = 5,
    TACT_EVENT_GESTURE = 6,
    TACT_EVENT_TEXT = 7
} tact_event_type;

/* Marks core-generated neutralization/state events; may combine with RESYNC. */
#define TACT_EVENT_FLAG_SYNTHETIC (1u << 0)
/* Marks state-query resynchronization frames; may combine with SYNTHETIC. */
#define TACT_EVENT_FLAG_RESYNC    (1u << 1)

/*
 * Backend feature bitmask returned in tact_capabilities.flags. Device-level
 * support is queried from a snapshot with tact_device_features_get().
 */
typedef enum tact_feature {
    TACT_FEATURE_HOTPLUG            = 1u << 0,
    TACT_FEATURE_STATE_QUERY        = 1u << 1,
    TACT_FEATURE_CONTACTS           = 1u << 2,
    TACT_FEATURE_GESTURES           = 1u << 3,
    TACT_FEATURE_TEXT               = 1u << 4,
    TACT_FEATURE_OUTPUT             = 1u << 5,
    TACT_FEATURE_FRAME_GROUPING     = 1u << 6,
    TACT_FEATURE_GAMEPAD            = 1u << 7,
    TACT_FEATURE_ACTIVE_LAYOUT_TEXT = 1u << 8,
    TACT_FEATURE_OUTPUT_LED         = 1u << 9,
    TACT_FEATURE_OUTPUT_RUMBLE      = 1u << 10,
    TACT_FEATURE_OUTPUT_REPORT      = 1u << 11
} tact_feature;

/*
 * Borrowed handle capabilities and selection snapshot. Pointer fields are
 * owned by the handle and remain valid until tact_close(). Any thread may
 * call tact_capabilities_get(); fields are initialized before tact_open()
 * returns. backend_name and diagnostics are never NULL; unavailable_reason is
 * non-NULL when backend == NONE. requested is the configuration selector
 * (AUTO for preferred lists); flags is the selected backend's TACT_FEATURE_*
 * mask; fallback_attempts counts failed start attempts in candidate order.
 * diagnostics is an immutable snapshot of selection/startup diagnostics.
 */
typedef struct tact_capabilities {
    tact_backend requested;
    tact_backend backend;
    uint32_t flags;
    const char *backend_name;
    const char *unavailable_reason;
    uint32_t compiled_features;
    uint32_t timestamp_source;
    uint32_t timestamp_resolution_ns;
    uint32_t fallback_attempts;
    const char *diagnostics;
} tact_capabilities;

/*
 * Timestamp provenance. Native OS timestamps are converted to the handle's
 * monotonic nanosecond clock (configured clock hook or tact_now_ns()).
 * Applications must treat the values as informational rather than as a
 * guarantee of sensor time.
 */
typedef enum tact_timestamp_source {
    TACT_TIMESTAMP_RECEIPT = 0,   /* handle clock receipt time */
    TACT_TIMESTAMP_OS_SERVER = 1, /* mapped OS/server clock, if ever available */
    TACT_TIMESTAMP_KERNEL = 2,    /* kernel/libinput/driver timestamp */
    TACT_TIMESTAMP_HARDWARE = 3   /* device-provided timestamp */
} tact_timestamp_source;

/*
 * Per-event timing snapshot returned by tact_drain_timed(). All fields are
 * copied values; no pointers. event_ns equals the parallel event timestamp.
 */
typedef struct tact_event_time {
    uint64_t event_ns;      /* same value as tact_event.timestamp_ns */
    uint64_t receipt_ns;    /* when Tactus accepted the event */
    uint32_t source;        /* tact_timestamp_source value */
    uint32_t resolution_ns; /* best-known native granularity, 0 unknown */
    uint64_t sequence;      /* global enqueue sequence, starts at 1 */
} tact_event_time;

/*
 * Copied ring/timestamp/output telemetry snapshot. Counts are cumulative for
 * the handle; ring_occupancy is a point-in-time snapshot. Output fields update
 * asynchronously on the input thread after queued commands complete.
 */
typedef struct tact_statistics {
    uint64_t dropped;              /* total dropped events */
    uint64_t ordinary_dropped;     /* drops when ordinary ring was full */
    uint64_t critical_dropped;     /* drops when full critical ring was full */
    uint64_t enqueue_attempts;     /* events offered to the ring */
    uint64_t enqueued;             /* events accepted into the ring */
    uint64_t ring_high_water;      /* maximum observed occupancy */
    uint64_t ring_occupancy;       /* current occupancy snapshot */
    uint64_t last_event_ns;        /* event time of last accepted event */
    uint64_t last_receipt_ns;      /* receipt time of last accepted event */
    uint64_t last_sequence;        /* sequence of last accepted event */
    uint32_t last_source;          /* tact_timestamp_source of last accepted */
    uint32_t last_resolution_ns;   /* resolution of last accepted event */
    uint64_t source_counts[TACT_TIMESTAMP_HARDWARE + 1];
                                   /* accepted events by timestamp source */
    uint32_t ring_capacity;
    uint32_t ring_ordinary_limit;
    /* Asynchronous output accounting; failures are observed here after the
     * input thread processes a queued command. */
    uint64_t output_attempts;       /* commands processed by input thread */
    uint64_t output_failures;       /* missing or failed backend callbacks */
    int32_t last_output_error;      /* last nonzero backend status, 0 if none */
} tact_statistics;

/* Device class hints (bitmask); controls are authoritative. */
typedef enum tact_device_class {
    TACT_DEVICE_CLASS_NONE = 0,
    TACT_DEVICE_CLASS_KEYBOARD = 1u << 0,
    TACT_DEVICE_CLASS_POINTER = 1u << 1,
    TACT_DEVICE_CLASS_GAMEPAD = 1u << 2,
    TACT_DEVICE_CLASS_JOYSTICK = 1u << 3,
    TACT_DEVICE_CLASS_MULTI_AXIS = 1u << 4,
    TACT_DEVICE_CLASS_TABLET = 1u << 5,
    TACT_DEVICE_CLASS_MEDIA = 1u << 6,
    TACT_DEVICE_CLASS_SWITCH = 1u << 7,
    TACT_DEVICE_CLASS_OTHER = 1u << 8
} tact_device_class;

/* Control value encoding families. */
typedef enum tact_control_kind {
    TACT_CONTROL_KIND_BUTTON = 1,
    TACT_CONTROL_KIND_SWITCH = 2,
    TACT_CONTROL_KIND_HAT = 3,
    TACT_CONTROL_KIND_RELATIVE_AXIS = 4,
    TACT_CONTROL_KIND_ABSOLUTE_AXIS = 5
} tact_control_kind;

/* Control metadata flags and fixed-point axis scale (1 << 30). */
/* Control metadata value field holds a valid current value. */
#define TACT_CONTROL_FLAG_VALUE_VALID (1u << 0)
/* Absolute axis spans [-FULL_SCALE, +FULL_SCALE] rather than [0, FULL_SCALE]. */
#define TACT_CONTROL_FLAG_BIPOLAR     (1u << 1)
/* Fixed-point absolute-axis/contact/gesture full scale (1 << 30). */
#define TACT_AXIS_FULL_SCALE          INT32_C(1073741824) /* 1 << 30 */

/* Semantic physical control roles; layout-independent, never translated text. */
typedef enum tact_control_role {
    TACT_ROLE_NONE = 0,

    /* Pointer */
    TACT_ROLE_POINTER_BUTTON_LEFT = 1,
    TACT_ROLE_POINTER_BUTTON_RIGHT = 2,
    TACT_ROLE_POINTER_BUTTON_MIDDLE = 3,
    TACT_ROLE_POINTER_BUTTON_BACK = 4,
    TACT_ROLE_POINTER_BUTTON_FORWARD = 5,
    TACT_ROLE_POINTER_X = 6,
    TACT_ROLE_POINTER_Y = 7,
    TACT_ROLE_WHEEL_X = 8,
    TACT_ROLE_WHEEL_Y = 9,

    /* Physical keyboard keys */
    TACT_ROLE_KEY_A = 10,
    TACT_ROLE_KEY_B = 11,
    TACT_ROLE_KEY_C = 12,
    TACT_ROLE_KEY_D = 13,
    TACT_ROLE_KEY_E = 14,
    TACT_ROLE_KEY_F = 15,
    TACT_ROLE_KEY_G = 16,
    TACT_ROLE_KEY_H = 17,
    TACT_ROLE_KEY_I = 18,
    TACT_ROLE_KEY_J = 19,
    TACT_ROLE_KEY_K = 20,
    TACT_ROLE_KEY_L = 21,
    TACT_ROLE_KEY_M = 22,
    TACT_ROLE_KEY_N = 23,
    TACT_ROLE_KEY_O = 24,
    TACT_ROLE_KEY_P = 25,
    TACT_ROLE_KEY_Q = 26,
    TACT_ROLE_KEY_R = 27,
    TACT_ROLE_KEY_S = 28,
    TACT_ROLE_KEY_T = 29,
    TACT_ROLE_KEY_U = 30,
    TACT_ROLE_KEY_V = 31,
    TACT_ROLE_KEY_W = 32,
    TACT_ROLE_KEY_X = 33,
    TACT_ROLE_KEY_Y = 34,
    TACT_ROLE_KEY_Z = 35,

    TACT_ROLE_KEY_0 = 36,
    TACT_ROLE_KEY_1 = 37,
    TACT_ROLE_KEY_2 = 38,
    TACT_ROLE_KEY_3 = 39,
    TACT_ROLE_KEY_4 = 40,
    TACT_ROLE_KEY_5 = 41,
    TACT_ROLE_KEY_6 = 42,
    TACT_ROLE_KEY_7 = 43,
    TACT_ROLE_KEY_8 = 44,
    TACT_ROLE_KEY_9 = 45,

    TACT_ROLE_KEY_F1 = 46,
    TACT_ROLE_KEY_F2 = 47,
    TACT_ROLE_KEY_F3 = 48,
    TACT_ROLE_KEY_F4 = 49,
    TACT_ROLE_KEY_F5 = 50,
    TACT_ROLE_KEY_F6 = 51,
    TACT_ROLE_KEY_F7 = 52,
    TACT_ROLE_KEY_F8 = 53,
    TACT_ROLE_KEY_F9 = 54,
    TACT_ROLE_KEY_F10 = 55,
    TACT_ROLE_KEY_F11 = 56,
    TACT_ROLE_KEY_F12 = 57,

    TACT_ROLE_KEY_ESCAPE = 58,
    TACT_ROLE_KEY_TAB = 59,
    TACT_ROLE_KEY_CAPS_LOCK = 60,
    TACT_ROLE_KEY_BACKSPACE = 61,
    TACT_ROLE_KEY_ENTER = 62,
    TACT_ROLE_KEY_SPACE = 63,
    TACT_ROLE_KEY_LEFT_SHIFT = 64,
    TACT_ROLE_KEY_RIGHT_SHIFT = 65,
    TACT_ROLE_KEY_LEFT_CONTROL = 66,
    TACT_ROLE_KEY_RIGHT_CONTROL = 67,
    TACT_ROLE_KEY_LEFT_ALT = 68,
    TACT_ROLE_KEY_RIGHT_ALT = 69,
    TACT_ROLE_KEY_LEFT_SUPER = 70,
    TACT_ROLE_KEY_RIGHT_SUPER = 71,
    TACT_ROLE_KEY_MINUS = 72,
    TACT_ROLE_KEY_EQUAL = 73,
    TACT_ROLE_KEY_LEFT_BRACKET = 74,
    TACT_ROLE_KEY_RIGHT_BRACKET = 75,
    TACT_ROLE_KEY_BACKSLASH = 76,
    TACT_ROLE_KEY_SEMICOLON = 77,
    TACT_ROLE_KEY_APOSTROPHE = 78,
    TACT_ROLE_KEY_GRAVE = 79,
    TACT_ROLE_KEY_COMMA = 80,
    TACT_ROLE_KEY_PERIOD = 81,
    TACT_ROLE_KEY_SLASH = 82,
    TACT_ROLE_KEY_INSERT = 83,
    TACT_ROLE_KEY_DELETE = 84,
    TACT_ROLE_KEY_HOME = 85,
    TACT_ROLE_KEY_END = 86,
    TACT_ROLE_KEY_PAGE_UP = 87,
    TACT_ROLE_KEY_PAGE_DOWN = 88,
    TACT_ROLE_KEY_UP = 89,
    TACT_ROLE_KEY_DOWN = 90,
    TACT_ROLE_KEY_LEFT = 91,
    TACT_ROLE_KEY_RIGHT = 92,

    TACT_ROLE_KEY_KP_0 = 93,
    TACT_ROLE_KEY_KP_1 = 94,
    TACT_ROLE_KEY_KP_2 = 95,
    TACT_ROLE_KEY_KP_3 = 96,
    TACT_ROLE_KEY_KP_4 = 97,
    TACT_ROLE_KEY_KP_5 = 98,
    TACT_ROLE_KEY_KP_6 = 99,
    TACT_ROLE_KEY_KP_7 = 100,
    TACT_ROLE_KEY_KP_8 = 101,
    TACT_ROLE_KEY_KP_9 = 102,
    TACT_ROLE_KEY_KP_DECIMAL = 103,
    TACT_ROLE_KEY_KP_DIVIDE = 104,
    TACT_ROLE_KEY_KP_MULTIPLY = 105,
    TACT_ROLE_KEY_KP_SUBTRACT = 106,
    TACT_ROLE_KEY_KP_ADD = 107,
    TACT_ROLE_KEY_KP_ENTER = 108,
    TACT_ROLE_KEY_NUM_LOCK = 109,
    TACT_ROLE_KEY_PRINT_SCREEN = 110,
    TACT_ROLE_KEY_SCROLL_LOCK = 111,
    TACT_ROLE_KEY_PAUSE = 112,
    TACT_ROLE_KEY_MENU = 113,

    /* Gamepad */
    TACT_ROLE_GAMEPAD_SOUTH = 114,
    TACT_ROLE_GAMEPAD_EAST = 115,
    TACT_ROLE_GAMEPAD_WEST = 116,
    TACT_ROLE_GAMEPAD_NORTH = 117,
    TACT_ROLE_GAMEPAD_DPAD_UP = 118,
    TACT_ROLE_GAMEPAD_DPAD_DOWN = 119,
    TACT_ROLE_GAMEPAD_DPAD_LEFT = 120,
    TACT_ROLE_GAMEPAD_DPAD_RIGHT = 121,
    TACT_ROLE_GAMEPAD_LEFT_SHOULDER = 122,
    TACT_ROLE_GAMEPAD_RIGHT_SHOULDER = 123,
    TACT_ROLE_GAMEPAD_LEFT_TRIGGER = 124,
    TACT_ROLE_GAMEPAD_RIGHT_TRIGGER = 125,
    TACT_ROLE_GAMEPAD_LEFT_STICK_X = 126,
    TACT_ROLE_GAMEPAD_LEFT_STICK_Y = 127,
    TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON = 128,
    TACT_ROLE_GAMEPAD_RIGHT_STICK_X = 129,
    TACT_ROLE_GAMEPAD_RIGHT_STICK_Y = 130,
    TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON = 131,
    TACT_ROLE_GAMEPAD_START = 132,
    TACT_ROLE_GAMEPAD_SELECT = 133,
    TACT_ROLE_GAMEPAD_HOME = 134,

    /* Joystick / multi-axis */
    TACT_ROLE_JOYSTICK_X = 135,
    TACT_ROLE_JOYSTICK_Y = 136,
    TACT_ROLE_JOYSTICK_Z = 137,
    TACT_ROLE_JOYSTICK_RX = 138,
    TACT_ROLE_JOYSTICK_RY = 139,
    TACT_ROLE_JOYSTICK_RZ = 140,
    TACT_ROLE_JOYSTICK_SLIDER = 141,
    TACT_ROLE_JOYSTICK_DIAL = 142,
    TACT_ROLE_JOYSTICK_WHEEL = 143,

    /* Media */
    TACT_ROLE_MEDIA_PLAY_PAUSE = 144,
    TACT_ROLE_MEDIA_STOP = 145,
    TACT_ROLE_MEDIA_NEXT = 146,
    TACT_ROLE_MEDIA_PREVIOUS = 147,
    TACT_ROLE_MEDIA_VOLUME_UP = 148,
    TACT_ROLE_MEDIA_VOLUME_DOWN = 149,
    TACT_ROLE_MEDIA_MUTE = 150,

    /* Switches */
    TACT_ROLE_SWITCH_LID = 151,
    TACT_ROLE_SWITCH_TABLET_MODE = 152
} tact_control_role;

/* Touch/pen contact lifecycle phases delivered in TACT_EVENT_CONTACT. */
typedef enum tact_contact_phase {
    TACT_CONTACT_PHASE_BEGIN = 1,
    TACT_CONTACT_PHASE_UPDATE = 2,
    TACT_CONTACT_PHASE_END = 3,
    TACT_CONTACT_PHASE_CANCEL = 4
} tact_contact_phase;

/* Contact tool kind; touchpads may report FINGER, pens PEN. */
typedef enum tact_contact_tool {
    TACT_CONTACT_TOOL_UNKNOWN = 0,
    TACT_CONTACT_TOOL_FINGER = 1,
    TACT_CONTACT_TOOL_PEN = 2,
    TACT_CONTACT_TOOL_ERASER = 3,
    TACT_CONTACT_TOOL_PALM = 4
} tact_contact_tool;

/* Backend-recognized gesture kinds. */
typedef enum tact_gesture_kind {
    TACT_GESTURE_NONE = 0,
    TACT_GESTURE_TAP = 1,
    TACT_GESTURE_DOUBLE_TAP = 2,
    TACT_GESTURE_HOLD = 3,
    TACT_GESTURE_SWIPE = 4,
    TACT_GESTURE_PINCH = 5,
    TACT_GESTURE_ROTATE = 6
} tact_gesture_kind;

/* Gesture lifecycle phases; CANCEL cancels incomplete recognition. */
typedef enum tact_gesture_phase {
    TACT_GESTURE_PHASE_BEGIN = 1,
    TACT_GESTURE_PHASE_UPDATE = 2,
    TACT_GESTURE_PHASE_END = 3,
    TACT_GESTURE_PHASE_CANCEL = 4
} tact_gesture_phase;

/*
 * Normalized contact payload in TACT_EVENT_CONTACT.data.contact. x/y/pressure
 * are in [0, TACT_AXIS_FULL_SCALE]; tilt_x/tilt_y are bipolar. contact_id is
 * device-local and reused only after prior END/CANCEL. Copied by value.
 */
typedef struct tact_contact_event {
    uint32_t contact_id;
    tact_contact_phase phase;
    tact_contact_tool tool;
    int32_t x;
    int32_t y;
    int32_t pressure;
    int32_t tilt_x;
    int32_t tilt_y;
} tact_contact_event;

/*
 * Normalized gesture payload in TACT_EVENT_GESTURE.data.gesture. x/y and
 * deltas use TACT_AXIS_FULL_SCALE as 1.0; scale is FULL_SCALE for 1.0;
 * rotation is millidegrees; fingers is recognized finger count.
 */
typedef struct tact_gesture_event {
    tact_gesture_kind kind;
    tact_gesture_phase phase;
    uint32_t fingers;
    int32_t x;
    int32_t y;
    int32_t delta_x;
    int32_t delta_y;
    int32_t scale;
    int32_t rotation;
} tact_gesture_event;

/* Typed payload union selected by tact_event.type. */
typedef union tact_event_data {
    tact_contact_event contact;
    tact_gesture_event gesture;
    uint32_t codepoint;
} tact_event_data;

/*
 * One normalized event copied by value into the caller's drain buffer.
 * timestamp_ns is on the handle's monotonic clock; type/flags are
 * tact_event_type/TACT_EVENT_FLAG_*; device_id/control_id identify metadata
 * (control_id 0 for topology); role is physical role or NONE; value is the
 * scalar for CONTROL/AXIS; frame groups report events (0 for synthetic);
 * data carries CONTACT/GESTURE/TEXT payloads. No cleanup is required.
 */
typedef struct tact_event {
    uint64_t timestamp_ns;
    uint32_t type;
    uint32_t flags;
    uint32_t device_id;
    uint32_t control_id;
    tact_control_role role;
    int32_t value;
    uint32_t frame;
    tact_event_data data;
} tact_event;

/*
 * Borrowed control metadata inside a tact_device_list snapshot. id is dense
 * and one-based per device; flags are static flags plus value validity; value
 * is the latest accepted snapshot value; name/unit may be NULL. All pointers
 * become invalid at tact_unload_devices().
 */
typedef struct tact_control_info {
    uint32_t id;
    tact_control_kind kind;
    uint32_t flags;
    tact_control_role role;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t native_type;
    uint32_t native_code;
    int32_t min_value;
    int32_t max_value;
    int32_t neutral_value;
    int32_t value;
    const char *name;
    const char *unit;
} tact_control_info;

/* Writable output kinds advertised in device/output metadata. */
typedef enum tact_output_kind {
    TACT_OUTPUT_KIND_NONE = 0,
    TACT_OUTPUT_KIND_RUMBLE = 1,
    TACT_OUTPUT_KIND_LED = 2,
    TACT_OUTPUT_KIND_FEATURE_REPORT = 3,
    TACT_OUTPUT_KIND_OUTPUT_REPORT = 4
} tact_output_kind;

/*
 * Borrowed output metadata inside a device snapshot. id is one-based per
 * device; report_size is required report bytes for report kinds (0 otherwise);
 * strings are owned by the snapshot until unload.
 */
typedef struct tact_output_info {
    uint32_t id;
    tact_output_kind kind;
    uint32_t flags;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t native_type;
    uint32_t native_code;
    int32_t min_value;
    int32_t max_value;
    uint32_t report_size;
    const char *name;
} tact_output_info;

/*
 * Borrowed device metadata inside a tact_device_list snapshot. id is
 * session-scoped/nonzero; controls, outputs, and name are owned by that
 * snapshot. max_contacts bounds concurrent contacts (0 none).
 */
typedef struct tact_device_info {
    uint32_t id;
    uint32_t class_flags;
    uint32_t vendor_id;
    uint32_t product_id;
    uint32_t bus;
    uint32_t control_count;
    uint32_t max_contacts;
    uint32_t output_count;
    const char *name;
    const tact_control_info *controls;
    const tact_output_info *outputs;
} tact_device_info;

/* Owned deep-copied snapshot returned by tact_load_devices(); release with
 * tact_unload_devices(). items is NULL when count == 0. */
typedef struct tact_device_list {
    uint32_t count;
    tact_device_info *items;
} tact_device_list;

/* Nonzero when non-NULL event matches DEVICE_ADDED; safe for NULL. */
static inline int tact_event_is_device_added(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_DEVICE_ADDED;
}

/* Nonzero when non-NULL event matches DEVICE_REMOVED; safe for NULL. */
static inline int tact_event_is_device_removed(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_DEVICE_REMOVED;
}

/* Nonzero when non-NULL event matches CONTROL; safe for NULL. */
static inline int tact_event_is_control(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_CONTROL;
}

/* Nonzero when non-NULL event matches AXIS; safe for NULL. */
static inline int tact_event_is_axis(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_AXIS;
}

/* Nonzero when non-NULL event matches SYNTHETIC flag; safe for NULL. */
static inline int tact_event_is_synthetic(const tact_event *event) {
    return event != NULL &&
           (event->flags & TACT_EVENT_FLAG_SYNTHETIC) != 0;
}

/* Nonzero when non-NULL event matches RESYNC flag; safe for NULL. */
static inline int tact_event_is_resync(const tact_event *event) {
    return event != NULL && (event->flags & TACT_EVENT_FLAG_RESYNC) != 0;
}

/* Nonzero when non-NULL event matches CONTACT; safe for NULL. */
static inline int tact_event_is_contact(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_CONTACT;
}

/* Nonzero when non-NULL event matches GESTURE; safe for NULL. */
static inline int tact_event_is_gesture(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_GESTURE;
}

/* Nonzero when non-NULL event matches TEXT; safe for NULL. */
static inline int tact_event_is_text(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_TEXT;
}

/* Allocation hook returning storage for size bytes; must be thread-safe. */
typedef void *(*tact_alloc_fn)(void *user, size_t size);
/* Free hook matching tact_alloc_fn; pointer may be NULL. Thread-safe. */
typedef void (*tact_free_fn)(void *user, void *ptr);
/* Monotonic nanosecond clock hook; must never return decreasing values. */
typedef uint64_t (*tact_clock_ns_fn)(void *user);

/*
 * Optional core allocation and clock hooks. alloc and free must either both
 * be NULL (default C allocator) or both be set; clock_ns NULL uses the default
 * regression-testable monotonic clock. config.hooks is copied by value at
 * tact_open and may be stack allocated, but user and the callbacks must remain
 * valid until tact_close AND until every snapshot loaded from the handle is
 * unloaded (snapshots retain the free hook/user). Core allocations (handle,
 * ring, locks, device metadata, snapshots) and receipt/host timestamps use
 * these hooks; platform backends may still use their own libc allocations.
 */
typedef struct tact_hooks {
    void *user;
    tact_alloc_fn alloc;
    tact_free_fn free;
    tact_clock_ns_fn clock_ns;
} tact_hooks;

/*
 * Handle creation configuration. backend selects a backend (AUTO default).
 * preferred/preferred_count optionally supplies an ordered selector list;
 * registered_name selects a registered CUSTOM backend. ring_capacity controls
 * the event ring size (0 = default 2048; else power of two in [64, 65536]).
 * error/error_capacity receive a NUL-terminated creation diagnosis on failure.
 * hooks NULL selects the default allocator/clock; otherwise it is copied.
 * caller_driven=0 runs a dedicated input thread; caller_driven!=0 starts the
 * backend on the caller thread and drives capture/output from the owner thread
 * via tact_wait_event() (or direct event polling).
 */
typedef struct tact_config {
    tact_backend backend;
    const tact_backend *preferred;
    size_t preferred_count;
    const char *registered_name;
    uint32_t ring_capacity;
    char *error;
    size_t error_capacity;
    const tact_hooks *hooks;
    int caller_driven;
} tact_config;

/* Default configuration: AUTO backend, default ring capacity, no error buffer. */
TACT_API tact_config tact_config_default(void);
/*
 * Open a handle from config (NULL selects default configuration). Sets
 * config->error to a NUL-terminated diagnosis on NULL return and clears it at
 * entry. preferred_count > 0 tries the listed selectors in order (invalid
 * entries return NULL). backend == CUSTOM requires registered_name and
 * returns NULL on unknown/failed backends. AUTO/preferred return a usable NONE
 * handle with diagnostics when no backend is available. ring_capacity == 0
 * selects the default 2048-slot ring; otherwise it must be a power of two in
 * [64, 65536]. hooks alloc/free must be paired. Caller-driven handles start
 * the backend synchronously on the calling thread, so start callbacks may run
 * before tact_open returns (AUTO/preferred still return a usable NONE handle
 * on failure). Returns NULL on invalid arguments, exhausted explicit backend,
 * or allocation/thread failure. Any thread may call once per handle.
 */
TACT_API tact *tact_open(const tact_config *config);
/*
 * Register/unregister an out-of-tree backend descriptor (see
 * <tactus_backend.h>). Returns 0 on success, -1 for invalid/duplicate/full
 * registry or unknown/built-in name. Unregister keeps existing handles valid;
 * registration slots are not reclaimed (bounded lifetime registry).
 */
TACT_API int tact_register_backend(const struct tact_backend_desc *desc);
/* Unregister by copied name; returns 0 or -1 if unknown/built-in/NULL. */
TACT_API int tact_unregister_backend(const char *name);
/* Stop and release a handle; NULL is a no-op. Must not race other calls. */
TACT_API void tact_close(tact *input);
/*
 * Return a borrowed capability snapshot, or NULL for NULL input. Pointer and
 * strings remain valid until tact_close(). Any thread.
 */
TACT_API const tact_capabilities *tact_capabilities_get(const tact *input);
/*
 * Return feature bits supported by a loaded device snapshot (contacts,
 * gamepad class, LED/rumble/report outputs). Returns 0 for NULL.
 */
TACT_API uint32_t tact_device_features_get(const tact_device_info *device);
/*
 * Change focus/capture state. Safe from one controller thread; may be called
 * while drain runs on another thread. Repeating current state is a no-op.
 * Returns 0 or -1 for NULL input. Input thread wakes asynchronously.
 */
TACT_API int tact_set_capture(tact *input, int focused, int captured);
/*
 * Drain up to capacity queued events. Single consumer; allocation-free. Returns
 * event count; NULL input/out or capacity == 0 returns 0. Events are copied
 * into out and removed from the ring.
 */
TACT_API size_t tact_drain(tact *input, tact_event *out, size_t capacity);
/*
 * Drain at most one event into out. Returns 1 when an event was copied, 0 when
 * the ring is empty, and -1 for NULL arguments. Single consumer; allocation-free.
 */
TACT_API int tact_poll_event(tact *input, tact_event *out);
/*
 * Wait for and consume one event from a caller-driven handle
 * (config.caller_driven != 0). First syncs capture, processes queued output,
 * and returns any already-queued event without blocking; otherwise invokes the
 * backend wait/timeout callback and retries. timeout_ms follows the shared
 * convention (negative waits indefinitely, 0 polls, positive bounds the wait).
 * Returns 1 when an event was copied, 0 on timeout/wake/NONE without an event,
 * and -1 for NULL arguments or non-caller-driven handles. Owner thread only.
 * Typical loop:
 *   while (tact_wait_event(input, &ev, 16) == 1) handle(&ev);
 */
TACT_API int tact_wait_event(tact *input, tact_event *out, int timeout_ms);
/*
 * Like tact_drain() but also copies parallel timestamp metadata in the same
 * order. Both arrays must hold capacity entries; allocation-free. Returns count
 * or 0 for NULL arrays/capacity == 0.
 */
TACT_API size_t tact_drain_timed(
    tact *input, tact_event *out, tact_event_time *time, size_t capacity);
/* Copy ring/timestamp/output statistics; returns 0 or -1 for NULL. Any thread. */
TACT_API int tact_statistics_get(
    const tact *input, tact_statistics *out);
/* Monotonic nanoseconds shared by timestamps; available without a handle. */
TACT_API uint64_t tact_now_ns(void);
/*
 * Deep-copy all devices/controls/outputs into an owned snapshot; NULL on
 * allocation failure or NULL input. Any thread; refresh on topology events.
 */
TACT_API tact_device_list *tact_load_devices(const tact *input);
/* Release a snapshot from tact_load_devices(); NULL is a no-op. */
TACT_API void tact_unload_devices(tact_device_list *devices);
/* Borrowed pointers into a loaded snapshot; NULL if not found or NULL args. */
TACT_API const tact_device_info *tact_find_device(
    const tact_device_list *devices, uint32_t device_id);
/* Find a control by dense device-local id; NULL if absent/NULL args. */
TACT_API const tact_control_info *tact_find_control(
    const tact_device_info *device, uint32_t control_id);
/* Find first control matching a physical role; NULL if absent/NULL args. */
TACT_API const tact_control_info *tact_find_control_by_role(
    const tact_device_info *device, tact_control_role role);
/*
 * Best-effort asynchronous output requests. Return 0 once queued, -1 for NULL
 * input/unknown or unsupported output/invalid size/full fixed-size queue.
 * Late backend failures are counted in tact_statistics_get(). Output calls are
 * safe from any one caller but not synchronized against close.
 */
/* Queue scalar/LED output; returns 0 queued or -1 invalid/unsupported. */
TACT_API int tact_set_output(
    tact *input, uint32_t device_id, uint32_t output_id, int32_t value);
/* Queue rumble; low/high are 0..65535 and duration 0 stops. */
TACT_API int tact_rumble(
    tact *input, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms);
/* Queue an output/feature report; size must equal nonzero report_size (<=64). */
TACT_API int tact_send_output_report(
    tact *input, uint32_t device_id, uint32_t output_id,
    const void *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* TACT_H */
