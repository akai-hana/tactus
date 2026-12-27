/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus - portable raw input acquisition for real-time applications.
 *
 * Owns OS raw input, a dedicated input thread, timestamped normalized events,
 * a lock-free SPSC ring, device/control metadata, and focus/capture gating
 * with synthetic neutralization.
 *
 * Threading:
 *   - tact_create/destroy: one owner, at startup and shutdown.
 *   - tact_set_capture: one thread (usually window/main); wakes the input
 *     thread on state changes. Repeating the current state is a no-op.
 *   - tact_drain: single consumer.
 *   - tact_load_devices: any thread; returns an owned snapshot.
 *   - tact_capabilities_get, tact_dropped_count, tact_now_ns: any thread.
 *
 * Values:
 *   - timestamp_ns: best available event timestamp in monotonic nanoseconds on
 *     the same clock as tact_now_ns(). Providers that have no native event
 *     timestamp use the receipt time. Use tact_drain_timed() to inspect the
 *     timestamp source, receipt time, resolution, and sequence number.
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
#define TACT_API __declspec(dllexport)
#else
#define TACT_API __declspec(dllimport)
#endif
#elif defined(TACT_SHARED) && (defined(__GNUC__) || defined(__clang__))
#define TACT_API __attribute__((visibility("default")))
#else
#define TACT_API
#endif

#define TACT_VERSION_MAJOR 1
#define TACT_VERSION_MINOR 1
#define TACT_VERSION_PATCH 0
#define TACT_VERSION_STRING "1.1.0"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tact tact;

typedef enum tact_backend {
    TACT_BACKEND_NONE = 0,
    TACT_BACKEND_AUTO = 1,       /* request only: choose best compiled backend */
    TACT_BACKEND_X11_XI2 = 2,
    TACT_BACKEND_EVDEV = 3,      /* Linux /dev/input evdev */
    TACT_BACKEND_WIN32 = 4,
    TACT_BACKEND_MACOS_HID = 5,  /* macOS IOHIDManager */
    TACT_BACKEND_FAKE = 6,       /* deterministic test backend */
    TACT_BACKEND_WAYLAND = 7     /* Linux/Wayland via libinput */
} tact_backend;

typedef enum tact_event_type {
    TACT_EVENT_DEVICE_ADDED = 1,
    TACT_EVENT_DEVICE_REMOVED = 2,
    TACT_EVENT_CONTROL = 3,
    TACT_EVENT_AXIS = 4,
    TACT_EVENT_CONTACT = 5,
    TACT_EVENT_GESTURE = 6,
    TACT_EVENT_TEXT = 7
} tact_event_type;

#define TACT_EVENT_FLAG_SYNTHETIC (1u << 0)
#define TACT_EVENT_FLAG_RESYNC    (1u << 1)

typedef struct tact_capabilities {
    tact_backend backend;
    uint32_t flags; /* TACT_CAP_* */
    const char *backend_name;
    const char *unavailable_reason; /* non-NULL when backend == NONE */
} tact_capabilities;

#define TACT_CAP_HOTPLUG     (1u << 0)
#define TACT_CAP_STATE_QUERY (1u << 1)
#define TACT_CAP_CONTACTS    (1u << 2)
#define TACT_CAP_GESTURES    (1u << 3)
#define TACT_CAP_TEXT        (1u << 4)
#define TACT_CAP_OUTPUT      (1u << 5)

/*
 * Timestamp provenance. Native OS timestamps are converted to the same
 * monotonic nanosecond clock as tact_now_ns(). Applications must treat the
 * values as informational rather than as a guarantee of sensor time.
 */
typedef enum tact_timestamp_source {
    TACT_TIMESTAMP_RECEIPT = 0,   /* userspace tact_now_ns() receipt time */
    TACT_TIMESTAMP_OS_SERVER = 1, /* mapped OS/server clock, if ever available */
    TACT_TIMESTAMP_KERNEL = 2,    /* kernel/libinput/driver timestamp */
    TACT_TIMESTAMP_HARDWARE = 3   /* device-provided timestamp */
} tact_timestamp_source;

typedef struct tact_event_time {
    uint64_t event_ns;      /* same value as tact_event.timestamp_ns */
    uint64_t receipt_ns;    /* when Tactus accepted the event */
    uint32_t source;        /* tact_timestamp_source value */
    uint32_t resolution_ns; /* best-known native granularity, 0 unknown */
    uint64_t sequence;      /* global enqueue sequence, starts at 1 */
} tact_event_time;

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
} tact_statistics;

typedef struct tact_backend_info {
    tact_backend requested;         /* original create request */
    tact_backend backend;           /* chosen backend, or NONE */
    uint32_t flags;                 /* chosen backend TACT_CAP_* flags */
    const char *backend_name;       /* stable name, never NULL */
    const char *unavailable_reason; /* non-NULL when backend == NONE */
    uint32_t timestamp_source;      /* default/current source hint */
    uint32_t timestamp_resolution_ns;
    uint32_t fallback_attempts;     /* number of failed start attempts */
    const char *diagnostics;        /* stable human-readable attempt log */
} tact_backend_info;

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

typedef enum tact_control_kind {
    TACT_CONTROL_KIND_BUTTON = 1,
    TACT_CONTROL_KIND_SWITCH = 2,
    TACT_CONTROL_KIND_HAT = 3,
    TACT_CONTROL_KIND_RELATIVE_AXIS = 4,
    TACT_CONTROL_KIND_ABSOLUTE_AXIS = 5
} tact_control_kind;

#define TACT_CONTROL_FLAG_VALUE_VALID (1u << 0)
#define TACT_CONTROL_FLAG_BIPOLAR     (1u << 1)
#define TACT_AXIS_FULL_SCALE          INT32_C(1073741824) /* 1 << 30 */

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

typedef enum tact_contact_phase {
    TACT_CONTACT_PHASE_BEGIN = 1,
    TACT_CONTACT_PHASE_UPDATE = 2,
    TACT_CONTACT_PHASE_END = 3,
    TACT_CONTACT_PHASE_CANCEL = 4
} tact_contact_phase;

typedef enum tact_contact_tool {
    TACT_CONTACT_TOOL_UNKNOWN = 0,
    TACT_CONTACT_TOOL_FINGER = 1,
    TACT_CONTACT_TOOL_PEN = 2,
    TACT_CONTACT_TOOL_ERASER = 3,
    TACT_CONTACT_TOOL_PALM = 4
} tact_contact_tool;

typedef enum tact_gesture_kind {
    TACT_GESTURE_NONE = 0,
    TACT_GESTURE_TAP = 1,
    TACT_GESTURE_DOUBLE_TAP = 2,
    TACT_GESTURE_HOLD = 3,
    TACT_GESTURE_SWIPE = 4,
    TACT_GESTURE_PINCH = 5,
    TACT_GESTURE_ROTATE = 6
} tact_gesture_kind;

typedef enum tact_gesture_phase {
    TACT_GESTURE_PHASE_BEGIN = 1,
    TACT_GESTURE_PHASE_UPDATE = 2,
    TACT_GESTURE_PHASE_END = 3,
    TACT_GESTURE_PHASE_CANCEL = 4
} tact_gesture_phase;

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

typedef union tact_event_data {
    tact_contact_event contact;
    tact_gesture_event gesture;
    uint32_t codepoint;
} tact_event_data;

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

typedef enum tact_output_kind {
    TACT_OUTPUT_KIND_NONE = 0,
    TACT_OUTPUT_KIND_RUMBLE = 1,
    TACT_OUTPUT_KIND_LED = 2,
    TACT_OUTPUT_KIND_FEATURE_REPORT = 3,
    TACT_OUTPUT_KIND_OUTPUT_REPORT = 4
} tact_output_kind;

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

typedef struct tact_device_list {
    uint32_t count;
    tact_device_info *items;
} tact_device_list;

static inline int tact_event_is_device_added(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_DEVICE_ADDED;
}

static inline int tact_event_is_device_removed(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_DEVICE_REMOVED;
}

static inline int tact_event_is_control(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_CONTROL;
}

static inline int tact_event_is_axis(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_AXIS;
}

static inline int tact_event_is_synthetic(const tact_event *event) {
    return event != NULL &&
           (event->flags & TACT_EVENT_FLAG_SYNTHETIC) != 0;
}

static inline int tact_event_is_resync(const tact_event *event) {
    return event != NULL && (event->flags & TACT_EVENT_FLAG_RESYNC) != 0;
}

static inline int tact_event_is_contact(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_CONTACT;
}

static inline int tact_event_is_gesture(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_GESTURE;
}

static inline int tact_event_is_text(const tact_event *event) {
    return event != NULL && event->type == TACT_EVENT_TEXT;
}

typedef enum tact_gamepad_layout {
    TACT_GAMEPAD_LAYOUT_GENERIC = 0,
    TACT_GAMEPAD_LAYOUT_XBOX = 1,
    TACT_GAMEPAD_LAYOUT_PLAYSTATION = 2,
    TACT_GAMEPAD_LAYOUT_NINTENDO = 3
} tact_gamepad_layout;

TACT_API tact *tact_create(tact_backend requested);
/* Try explicit candidate backends in the supplied order, falling back on
 * initialization failures. Invalid entries are rejected; unsupported compiled
 * backends are skipped and reported in diagnostics. Candidates may not contain
 * AUTO or NONE. Returns NULL for invalid arguments/count == 0. */
TACT_API tact *tact_create_preferred(
    const tact_backend *candidates, size_t count);
TACT_API void tact_destroy(tact *input);
TACT_API const tact_capabilities *tact_capabilities_get(const tact *input);
TACT_API int tact_set_capture(tact *input, int focused, int captured);
TACT_API size_t tact_drain(tact *input, tact_event *out, size_t capacity);
/* Drain events and parallel timestamp metadata in the same order. Both output
 * arrays must be non-NULL and have capacity entries. Allocation-free. */
TACT_API size_t tact_drain_timed(
    tact *input, tact_event *out, tact_event_time *time, size_t capacity);
TACT_API uint64_t tact_dropped_count(const tact *input);
TACT_API int tact_statistics_get(
    const tact *input, tact_statistics *out);
TACT_API int tact_backend_info_get(
    const tact *input, tact_backend_info *out);
TACT_API uint64_t tact_now_ns(void);
TACT_API tact_device_list *tact_load_devices(const tact *input);
TACT_API void tact_unload_devices(tact_device_list *devices);
TACT_API const tact_device_info *tact_find_device(
    const tact_device_list *devices, uint32_t device_id);
TACT_API const tact_control_info *tact_find_control(
    const tact_device_info *device, uint32_t control_id);
TACT_API const tact_control_info *tact_find_control_by_role(
    const tact_device_info *device, tact_control_role role);
TACT_API const char *tact_gamepad_button_label(
    tact_control_role role, tact_gamepad_layout layout);
TACT_API int tact_set_output(
    tact *input, uint32_t device_id, uint32_t output_id, int32_t value);
TACT_API int tact_rumble(
    tact *input, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms);
TACT_API int tact_send_output_report(
    tact *input, uint32_t device_id, uint32_t output_id,
    const void *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* TACT_H */
