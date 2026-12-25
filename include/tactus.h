/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus - portable raw input acquisition for real-time applications.
 *
 * Owns OS raw input, a dedicated input thread, timestamped normalized events,
 * a lock-free SPSC ring, device/control metadata, and focus/capture gating
 * with synthetic neutralization.
 *
 * Threading:
 *   - tactus_create/destroy: one owner, at startup and shutdown.
 *   - tactus_set_capture: one thread (usually window/main); wakes the input
 *     thread on state changes. Repeating the current state is a no-op.
 *   - tactus_drain: single consumer.
 *   - tactus_load_devices: any thread; returns an owned snapshot.
 *   - tactus_capabilities_get, tactus_dropped_count, tactus_now_ns: any thread.
 *
 * Values:
 *   - timestamp_ns: monotonic nanoseconds, same clock as tactus_now_ns().
 *   - Button: 0 up, 1 down. Switch: persistent 0/1. Hat: 0 neutral, then
 *     1..8 clockwise from north (N, NE, E, SE, S, SW, W, NW).
 *   - Absolute axes: fixed-point in [-TACTUS_AXIS_FULL_SCALE,
 *     TACTUS_AXIS_FULL_SCALE] when bipolar, or [0, TACTUS_AXIS_FULL_SCALE]
 *     when unilateral. Bipolar axes have no deadzone applied by Tactus.
 *   - Relative axes: raw integer delta in the unit described by metadata
 *     (for example pointer counts or wheel units with 120 per detent).
 *   - Contacts: normalized coordinates/pressure in [0, TACTUS_AXIS_FULL_SCALE]
 *     and tilt in [-TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE].
 *   - Gestures: normalized positions/deltas use TACTUS_AXIS_FULL_SCALE as
 *     1.0; pinch scale uses FULL_SCALE for 1.0; rotation is millidegrees.
 *   - Text: one Unicode scalar value per event; dead-key composition is
 *     performed by the platform and IME/full composition stays with the
 *     focused application.
 *
 * Physical control roles describe physical controls, never active-layout
 * symbols.  Optional translated text is delivered as TACTUS_EVENT_TEXT.
 */
#ifndef TACTUS_H
#define TACTUS_H

#include <stddef.h>
#include <stdint.h>

/*
 * Symbol visibility/export macro for static and shared builds.
 * Consumers of a Windows DLL define TACTUS_SHARED; the library build also
 * defines TACTUS_BUILDING_LIBRARY. Static builds need no extra definitions.
 */
#if defined(TACTUS_SHARED) && defined(_WIN32)
#if defined(TACTUS_BUILDING_LIBRARY)
#define TACTUS_API __declspec(dllexport)
#else
#define TACTUS_API __declspec(dllimport)
#endif
#elif defined(TACTUS_SHARED) && (defined(__GNUC__) || defined(__clang__))
#define TACTUS_API __attribute__((visibility("default")))
#else
#define TACTUS_API
#endif

#define TACTUS_VERSION_MAJOR 0
#define TACTUS_VERSION_MINOR 3
#define TACTUS_VERSION_PATCH 0
#define TACTUS_VERSION_STRING "0.3.0"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tactus tactus;

typedef enum tactus_backend {
    TACTUS_BACKEND_NONE = 0,
    TACTUS_BACKEND_AUTO = 1,       /* request only: choose best compiled backend */
    TACTUS_BACKEND_X11_XI2 = 2,
    TACTUS_BACKEND_EVDEV = 3,      /* Linux /dev/input evdev */
    TACTUS_BACKEND_WIN32 = 4,
    TACTUS_BACKEND_MACOS_HID = 5,  /* macOS IOHIDManager */
    TACTUS_BACKEND_FAKE = 6,       /* deterministic test backend */
    TACTUS_BACKEND_WAYLAND = 7     /* Linux/Wayland via libinput */
} tactus_backend;

typedef enum tactus_event_type {
    TACTUS_EVENT_DEVICE_ADDED = 1,
    TACTUS_EVENT_DEVICE_REMOVED = 2,
    TACTUS_EVENT_CONTROL = 3,
    TACTUS_EVENT_AXIS = 4,
    TACTUS_EVENT_CONTACT = 5,
    TACTUS_EVENT_GESTURE = 6,
    TACTUS_EVENT_TEXT = 7
} tactus_event_type;

#define TACTUS_EVENT_FLAG_SYNTHETIC (1u << 0)
#define TACTUS_EVENT_FLAG_RESYNC    (1u << 1)

typedef struct tactus_capabilities {
    tactus_backend backend;
    uint32_t flags; /* TACTUS_CAP_* */
    const char *backend_name;
    const char *unavailable_reason; /* non-NULL when backend == NONE */
} tactus_capabilities;

#define TACTUS_CAP_HOTPLUG     (1u << 0)
#define TACTUS_CAP_STATE_QUERY (1u << 1)
#define TACTUS_CAP_CONTACTS    (1u << 2)
#define TACTUS_CAP_GESTURES    (1u << 3)
#define TACTUS_CAP_TEXT        (1u << 4)
#define TACTUS_CAP_OUTPUT      (1u << 5)

typedef enum tactus_device_class {
    TACTUS_DEVICE_CLASS_NONE = 0,
    TACTUS_DEVICE_CLASS_KEYBOARD = 1u << 0,
    TACTUS_DEVICE_CLASS_POINTER = 1u << 1,
    TACTUS_DEVICE_CLASS_GAMEPAD = 1u << 2,
    TACTUS_DEVICE_CLASS_JOYSTICK = 1u << 3,
    TACTUS_DEVICE_CLASS_MULTI_AXIS = 1u << 4,
    TACTUS_DEVICE_CLASS_TABLET = 1u << 5,
    TACTUS_DEVICE_CLASS_MEDIA = 1u << 6,
    TACTUS_DEVICE_CLASS_SWITCH = 1u << 7,
    TACTUS_DEVICE_CLASS_OTHER = 1u << 8
} tactus_device_class;

typedef enum tactus_control_kind {
    TACTUS_CONTROL_KIND_BUTTON = 1,
    TACTUS_CONTROL_KIND_SWITCH = 2,
    TACTUS_CONTROL_KIND_HAT = 3,
    TACTUS_CONTROL_KIND_RELATIVE_AXIS = 4,
    TACTUS_CONTROL_KIND_ABSOLUTE_AXIS = 5
} tactus_control_kind;

#define TACTUS_CONTROL_FLAG_VALUE_VALID (1u << 0)
#define TACTUS_CONTROL_FLAG_BIPOLAR     (1u << 1)
#define TACTUS_AXIS_FULL_SCALE          INT32_C(1073741824) /* 1 << 30 */

typedef enum tactus_control_role {
    TACTUS_ROLE_NONE = 0,

    /* Pointer */
    TACTUS_ROLE_POINTER_BUTTON_LEFT,
    TACTUS_ROLE_POINTER_BUTTON_RIGHT,
    TACTUS_ROLE_POINTER_BUTTON_MIDDLE,
    TACTUS_ROLE_POINTER_BUTTON_BACK,
    TACTUS_ROLE_POINTER_BUTTON_FORWARD,
    TACTUS_ROLE_POINTER_X,
    TACTUS_ROLE_POINTER_Y,
    TACTUS_ROLE_WHEEL_X,
    TACTUS_ROLE_WHEEL_Y,

    /* Physical keyboard keys */
    TACTUS_ROLE_KEY_A,
    TACTUS_ROLE_KEY_B,
    TACTUS_ROLE_KEY_C,
    TACTUS_ROLE_KEY_D,
    TACTUS_ROLE_KEY_E,
    TACTUS_ROLE_KEY_F,
    TACTUS_ROLE_KEY_G,
    TACTUS_ROLE_KEY_H,
    TACTUS_ROLE_KEY_I,
    TACTUS_ROLE_KEY_J,
    TACTUS_ROLE_KEY_K,
    TACTUS_ROLE_KEY_L,
    TACTUS_ROLE_KEY_M,
    TACTUS_ROLE_KEY_N,
    TACTUS_ROLE_KEY_O,
    TACTUS_ROLE_KEY_P,
    TACTUS_ROLE_KEY_Q,
    TACTUS_ROLE_KEY_R,
    TACTUS_ROLE_KEY_S,
    TACTUS_ROLE_KEY_T,
    TACTUS_ROLE_KEY_U,
    TACTUS_ROLE_KEY_V,
    TACTUS_ROLE_KEY_W,
    TACTUS_ROLE_KEY_X,
    TACTUS_ROLE_KEY_Y,
    TACTUS_ROLE_KEY_Z,

    TACTUS_ROLE_KEY_0,
    TACTUS_ROLE_KEY_1,
    TACTUS_ROLE_KEY_2,
    TACTUS_ROLE_KEY_3,
    TACTUS_ROLE_KEY_4,
    TACTUS_ROLE_KEY_5,
    TACTUS_ROLE_KEY_6,
    TACTUS_ROLE_KEY_7,
    TACTUS_ROLE_KEY_8,
    TACTUS_ROLE_KEY_9,

    TACTUS_ROLE_KEY_F1,
    TACTUS_ROLE_KEY_F2,
    TACTUS_ROLE_KEY_F3,
    TACTUS_ROLE_KEY_F4,
    TACTUS_ROLE_KEY_F5,
    TACTUS_ROLE_KEY_F6,
    TACTUS_ROLE_KEY_F7,
    TACTUS_ROLE_KEY_F8,
    TACTUS_ROLE_KEY_F9,
    TACTUS_ROLE_KEY_F10,
    TACTUS_ROLE_KEY_F11,
    TACTUS_ROLE_KEY_F12,

    TACTUS_ROLE_KEY_ESCAPE,
    TACTUS_ROLE_KEY_TAB,
    TACTUS_ROLE_KEY_CAPS_LOCK,
    TACTUS_ROLE_KEY_BACKSPACE,
    TACTUS_ROLE_KEY_ENTER,
    TACTUS_ROLE_KEY_SPACE,
    TACTUS_ROLE_KEY_LEFT_SHIFT,
    TACTUS_ROLE_KEY_RIGHT_SHIFT,
    TACTUS_ROLE_KEY_LEFT_CONTROL,
    TACTUS_ROLE_KEY_RIGHT_CONTROL,
    TACTUS_ROLE_KEY_LEFT_ALT,
    TACTUS_ROLE_KEY_RIGHT_ALT,
    TACTUS_ROLE_KEY_LEFT_SUPER,
    TACTUS_ROLE_KEY_RIGHT_SUPER,
    TACTUS_ROLE_KEY_MINUS,
    TACTUS_ROLE_KEY_EQUAL,
    TACTUS_ROLE_KEY_LEFT_BRACKET,
    TACTUS_ROLE_KEY_RIGHT_BRACKET,
    TACTUS_ROLE_KEY_BACKSLASH,
    TACTUS_ROLE_KEY_SEMICOLON,
    TACTUS_ROLE_KEY_APOSTROPHE,
    TACTUS_ROLE_KEY_GRAVE,
    TACTUS_ROLE_KEY_COMMA,
    TACTUS_ROLE_KEY_PERIOD,
    TACTUS_ROLE_KEY_SLASH,
    TACTUS_ROLE_KEY_INSERT,
    TACTUS_ROLE_KEY_DELETE,
    TACTUS_ROLE_KEY_HOME,
    TACTUS_ROLE_KEY_END,
    TACTUS_ROLE_KEY_PAGE_UP,
    TACTUS_ROLE_KEY_PAGE_DOWN,
    TACTUS_ROLE_KEY_UP,
    TACTUS_ROLE_KEY_DOWN,
    TACTUS_ROLE_KEY_LEFT,
    TACTUS_ROLE_KEY_RIGHT,

    TACTUS_ROLE_KEY_KP_0,
    TACTUS_ROLE_KEY_KP_1,
    TACTUS_ROLE_KEY_KP_2,
    TACTUS_ROLE_KEY_KP_3,
    TACTUS_ROLE_KEY_KP_4,
    TACTUS_ROLE_KEY_KP_5,
    TACTUS_ROLE_KEY_KP_6,
    TACTUS_ROLE_KEY_KP_7,
    TACTUS_ROLE_KEY_KP_8,
    TACTUS_ROLE_KEY_KP_9,
    TACTUS_ROLE_KEY_KP_DECIMAL,
    TACTUS_ROLE_KEY_KP_DIVIDE,
    TACTUS_ROLE_KEY_KP_MULTIPLY,
    TACTUS_ROLE_KEY_KP_SUBTRACT,
    TACTUS_ROLE_KEY_KP_ADD,
    TACTUS_ROLE_KEY_KP_ENTER,
    TACTUS_ROLE_KEY_NUM_LOCK,
    TACTUS_ROLE_KEY_PRINT_SCREEN,
    TACTUS_ROLE_KEY_SCROLL_LOCK,
    TACTUS_ROLE_KEY_PAUSE,
    TACTUS_ROLE_KEY_MENU,

    /* Gamepad */
    TACTUS_ROLE_GAMEPAD_SOUTH,
    TACTUS_ROLE_GAMEPAD_EAST,
    TACTUS_ROLE_GAMEPAD_WEST,
    TACTUS_ROLE_GAMEPAD_NORTH,
    TACTUS_ROLE_GAMEPAD_DPAD_UP,
    TACTUS_ROLE_GAMEPAD_DPAD_DOWN,
    TACTUS_ROLE_GAMEPAD_DPAD_LEFT,
    TACTUS_ROLE_GAMEPAD_DPAD_RIGHT,
    TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER,
    TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER,
    TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER,
    TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER,
    TACTUS_ROLE_GAMEPAD_LEFT_STICK_X,
    TACTUS_ROLE_GAMEPAD_LEFT_STICK_Y,
    TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON,
    TACTUS_ROLE_GAMEPAD_RIGHT_STICK_X,
    TACTUS_ROLE_GAMEPAD_RIGHT_STICK_Y,
    TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON,
    TACTUS_ROLE_GAMEPAD_START,
    TACTUS_ROLE_GAMEPAD_SELECT,
    TACTUS_ROLE_GAMEPAD_HOME,

    /* Joystick / multi-axis */
    TACTUS_ROLE_JOYSTICK_X,
    TACTUS_ROLE_JOYSTICK_Y,
    TACTUS_ROLE_JOYSTICK_Z,
    TACTUS_ROLE_JOYSTICK_RX,
    TACTUS_ROLE_JOYSTICK_RY,
    TACTUS_ROLE_JOYSTICK_RZ,
    TACTUS_ROLE_JOYSTICK_SLIDER,
    TACTUS_ROLE_JOYSTICK_DIAL,
    TACTUS_ROLE_JOYSTICK_WHEEL,

    /* Media */
    TACTUS_ROLE_MEDIA_PLAY_PAUSE,
    TACTUS_ROLE_MEDIA_STOP,
    TACTUS_ROLE_MEDIA_NEXT,
    TACTUS_ROLE_MEDIA_PREVIOUS,
    TACTUS_ROLE_MEDIA_VOLUME_UP,
    TACTUS_ROLE_MEDIA_VOLUME_DOWN,
    TACTUS_ROLE_MEDIA_MUTE,

    /* Switches */
    TACTUS_ROLE_SWITCH_LID,
    TACTUS_ROLE_SWITCH_TABLET_MODE
} tactus_control_role;

typedef enum tactus_contact_phase {
    TACTUS_CONTACT_PHASE_BEGIN = 1,
    TACTUS_CONTACT_PHASE_UPDATE = 2,
    TACTUS_CONTACT_PHASE_END = 3,
    TACTUS_CONTACT_PHASE_CANCEL = 4
} tactus_contact_phase;

typedef enum tactus_contact_tool {
    TACTUS_CONTACT_TOOL_UNKNOWN = 0,
    TACTUS_CONTACT_TOOL_FINGER = 1,
    TACTUS_CONTACT_TOOL_PEN = 2,
    TACTUS_CONTACT_TOOL_ERASER = 3,
    TACTUS_CONTACT_TOOL_PALM = 4
} tactus_contact_tool;

typedef enum tactus_gesture_kind {
    TACTUS_GESTURE_NONE = 0,
    TACTUS_GESTURE_TAP = 1,
    TACTUS_GESTURE_DOUBLE_TAP = 2,
    TACTUS_GESTURE_HOLD = 3,
    TACTUS_GESTURE_SWIPE = 4,
    TACTUS_GESTURE_PINCH = 5,
    TACTUS_GESTURE_ROTATE = 6
} tactus_gesture_kind;

typedef enum tactus_gesture_phase {
    TACTUS_GESTURE_PHASE_BEGIN = 1,
    TACTUS_GESTURE_PHASE_UPDATE = 2,
    TACTUS_GESTURE_PHASE_END = 3,
    TACTUS_GESTURE_PHASE_CANCEL = 4
} tactus_gesture_phase;

typedef struct tactus_contact_event {
    uint32_t contact_id;
    tactus_contact_phase phase;
    tactus_contact_tool tool;
    int32_t x;
    int32_t y;
    int32_t pressure;
    int32_t tilt_x;
    int32_t tilt_y;
} tactus_contact_event;

typedef struct tactus_gesture_event {
    tactus_gesture_kind kind;
    tactus_gesture_phase phase;
    uint32_t fingers;
    int32_t x;
    int32_t y;
    int32_t delta_x;
    int32_t delta_y;
    int32_t scale;
    int32_t rotation;
} tactus_gesture_event;

typedef union tactus_event_data {
    tactus_contact_event contact;
    tactus_gesture_event gesture;
    uint32_t codepoint;
} tactus_event_data;

typedef struct tactus_event {
    uint64_t timestamp_ns;
    uint32_t type;
    uint32_t flags;
    uint32_t device_id;
    uint32_t control_id;
    tactus_control_role role;
    int32_t value;
    uint32_t frame;
    tactus_event_data data;
} tactus_event;

typedef struct tactus_control_info {
    uint32_t id;
    tactus_control_kind kind;
    uint32_t flags;
    tactus_control_role role;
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
} tactus_control_info;

typedef enum tactus_output_kind {
    TACTUS_OUTPUT_KIND_NONE = 0,
    TACTUS_OUTPUT_KIND_RUMBLE = 1,
    TACTUS_OUTPUT_KIND_LED = 2,
    TACTUS_OUTPUT_KIND_FEATURE_REPORT = 3,
    TACTUS_OUTPUT_KIND_OUTPUT_REPORT = 4
} tactus_output_kind;

typedef struct tactus_output_info {
    uint32_t id;
    tactus_output_kind kind;
    uint32_t flags;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t native_type;
    uint32_t native_code;
    int32_t min_value;
    int32_t max_value;
    uint32_t report_size;
    const char *name;
} tactus_output_info;

typedef struct tactus_device_info {
    uint32_t id;
    uint32_t class_flags;
    uint32_t vendor_id;
    uint32_t product_id;
    uint32_t bus;
    uint32_t control_count;
    uint32_t max_contacts;
    uint32_t output_count;
    const char *name;
    const tactus_control_info *controls;
    const tactus_output_info *outputs;
} tactus_device_info;

typedef struct tactus_device_list {
    uint32_t count;
    tactus_device_info *items;
} tactus_device_list;

static inline int tactus_event_is_device_added(const tactus_event *event) {
    return event != NULL && event->type == TACTUS_EVENT_DEVICE_ADDED;
}

static inline int tactus_event_is_device_removed(const tactus_event *event) {
    return event != NULL && event->type == TACTUS_EVENT_DEVICE_REMOVED;
}

static inline int tactus_event_is_control(const tactus_event *event) {
    return event != NULL && event->type == TACTUS_EVENT_CONTROL;
}

static inline int tactus_event_is_axis(const tactus_event *event) {
    return event != NULL && event->type == TACTUS_EVENT_AXIS;
}

static inline int tactus_event_is_synthetic(const tactus_event *event) {
    return event != NULL &&
           (event->flags & TACTUS_EVENT_FLAG_SYNTHETIC) != 0;
}

static inline int tactus_event_is_resync(const tactus_event *event) {
    return event != NULL && (event->flags & TACTUS_EVENT_FLAG_RESYNC) != 0;
}

static inline int tactus_event_is_contact(const tactus_event *event) {
    return event != NULL && event->type == TACTUS_EVENT_CONTACT;
}

static inline int tactus_event_is_gesture(const tactus_event *event) {
    return event != NULL && event->type == TACTUS_EVENT_GESTURE;
}

static inline int tactus_event_is_text(const tactus_event *event) {
    return event != NULL && event->type == TACTUS_EVENT_TEXT;
}

typedef enum tactus_gamepad_layout {
    TACTUS_GAMEPAD_LAYOUT_GENERIC = 0,
    TACTUS_GAMEPAD_LAYOUT_XBOX = 1,
    TACTUS_GAMEPAD_LAYOUT_PLAYSTATION = 2,
    TACTUS_GAMEPAD_LAYOUT_NINTENDO = 3
} tactus_gamepad_layout;

TACTUS_API tactus *tactus_create(tactus_backend requested);
TACTUS_API void tactus_destroy(tactus *input);
TACTUS_API const tactus_capabilities *tactus_capabilities_get(const tactus *input);
TACTUS_API int tactus_set_capture(tactus *input, int focused, int captured);
TACTUS_API size_t tactus_drain(tactus *input, tactus_event *out, size_t capacity);
TACTUS_API uint64_t tactus_dropped_count(const tactus *input);
TACTUS_API uint64_t tactus_now_ns(void);
TACTUS_API tactus_device_list *tactus_load_devices(const tactus *input);
TACTUS_API void tactus_unload_devices(tactus_device_list *devices);
TACTUS_API const tactus_device_info *tactus_find_device(
    const tactus_device_list *devices, uint32_t device_id);
TACTUS_API const tactus_control_info *tactus_find_control(
    const tactus_device_info *device, uint32_t control_id);
TACTUS_API const tactus_control_info *tactus_find_control_by_role(
    const tactus_device_info *device, tactus_control_role role);
TACTUS_API const char *tactus_gamepad_button_label(
    tactus_control_role role, tactus_gamepad_layout layout);
TACTUS_API int tactus_set_output(
    tactus *input, uint32_t device_id, uint32_t output_id, int32_t value);
TACTUS_API int tactus_rumble(
    tactus *input, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms);
TACTUS_API int tactus_send_output_report(
    tactus *input, uint32_t device_id, uint32_t output_id,
    const void *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* TACTUS_H */
