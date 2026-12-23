/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus - portable raw input acquisition for real-time applications.
 *
 * Owns OS raw input, a dedicated input thread, timestamped normalized events,
 * a lock-free SPSC ring, and focus/capture gating with synthetic releases.
 * Policy (bindings, action mapping, simulation ticks) belongs to the caller.
 *
 * Threading:
 *   - tactus_create/destroy: one owner, at startup and shutdown.
 *   - tactus_set_capture: one thread (usually window/main); wakes the input
 *     thread on state changes. Repeating the current state is a no-op.
 *   - tactus_drain: single consumer.
 *   - tactus_capabilities_get, tactus_dropped_count, tactus_now_ns: any thread.
 *     Capabilities are immutable after create; dropped_count is a snapshot.
 *
 * Units:
 *   - timestamp_ns: monotonic nanoseconds, same clock as tactus_now_ns().
 *   - mouse motion: relative unaccelerated device counts; +dx right, +dy down.
 *     X11, Win32, Wayland, EVDEV, and macOS ignore absolute pointer reports;
 *     X11 and Wayland round raw deltas to nearest integer.
 *   - wheel: 120 units per detent; +value up, +value_y right. X11 maps buttons
 *     4/5 to +/-120 vertical and 6/7 to -/+120 horizontal; Win32 passes through
 *     the RAWMOUSE delta; Wayland/EVDEV pass through v120/high-resolution
 *     deltas; macOS scales HID wheel steps to 120 units.
 *   - keys/buttons: portable tactus_key codes named by the active layout's
 *     unshifted symbol, not physical key position. Unmapped symbols report
 *     TACTUS_KEY_UNKNOWN. EVDEV maps Linux key codes directly (layout
 *     independent); Wayland maps through xkbcommon.
 */
#ifndef TACTUS_H
#define TACTUS_H

#include <stddef.h>
#include <stdint.h>

#define TACTUS_VERSION_MAJOR 0
#define TACTUS_VERSION_MINOR 1
#define TACTUS_VERSION_PATCH 0
#define TACTUS_VERSION_STRING "0.1.0"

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
    TACTUS_EVENT_MOUSE_MOTION = 1,
    TACTUS_EVENT_MOUSE_BUTTON = 2,
    TACTUS_EVENT_WHEEL = 3,
    TACTUS_EVENT_KEY = 4
} tactus_event_type;

/* Event flags. */
#define TACTUS_EVENT_FLAG_SYNTHETIC (1u << 0)

/* Capability flags reported by tactus_capabilities.flags. */
#define TACTUS_CAP_MOUSE      (1u << 0)
#define TACTUS_CAP_KEYBOARD   (1u << 1)
#define TACTUS_CAP_WHEEL      (1u << 2)
#define TACTUS_CAP_RAW_MOTION (1u << 3)

/* Portable key/button codes. Keyboard codes follow the active layout's
 * unshifted symbols; mouse buttons are namespaced at the end. UNKNOWN is
 * reported for unmapped native codes rather than aliasing another key. */
typedef enum tactus_key {
    TACTUS_KEY_UNKNOWN = 0,

    TACTUS_KEY_A = 1,
    TACTUS_KEY_B,
    TACTUS_KEY_C,
    TACTUS_KEY_D,
    TACTUS_KEY_E,
    TACTUS_KEY_F,
    TACTUS_KEY_G,
    TACTUS_KEY_H,
    TACTUS_KEY_I,
    TACTUS_KEY_J,
    TACTUS_KEY_K,
    TACTUS_KEY_L,
    TACTUS_KEY_M,
    TACTUS_KEY_N,
    TACTUS_KEY_O,
    TACTUS_KEY_P,
    TACTUS_KEY_Q,
    TACTUS_KEY_R,
    TACTUS_KEY_S,
    TACTUS_KEY_T,
    TACTUS_KEY_U,
    TACTUS_KEY_V,
    TACTUS_KEY_W,
    TACTUS_KEY_X,
    TACTUS_KEY_Y,
    TACTUS_KEY_Z,

    TACTUS_KEY_0 = 27,
    TACTUS_KEY_1,
    TACTUS_KEY_2,
    TACTUS_KEY_3,
    TACTUS_KEY_4,
    TACTUS_KEY_5,
    TACTUS_KEY_6,
    TACTUS_KEY_7,
    TACTUS_KEY_8,
    TACTUS_KEY_9,

    TACTUS_KEY_F1 = 37,
    TACTUS_KEY_F2,
    TACTUS_KEY_F3,
    TACTUS_KEY_F4,
    TACTUS_KEY_F5,
    TACTUS_KEY_F6,
    TACTUS_KEY_F7,
    TACTUS_KEY_F8,
    TACTUS_KEY_F9,
    TACTUS_KEY_F10,
    TACTUS_KEY_F11,
    TACTUS_KEY_F12,

    TACTUS_KEY_ESCAPE = 49,
    TACTUS_KEY_TAB,
    TACTUS_KEY_CAPS_LOCK,
    TACTUS_KEY_BACKSPACE,
    TACTUS_KEY_ENTER,
    TACTUS_KEY_SPACE,

    TACTUS_KEY_LEFT_SHIFT = 55,
    TACTUS_KEY_RIGHT_SHIFT,
    TACTUS_KEY_LEFT_CONTROL,
    TACTUS_KEY_RIGHT_CONTROL,
    TACTUS_KEY_LEFT_ALT,
    TACTUS_KEY_RIGHT_ALT,
    TACTUS_KEY_LEFT_SUPER,
    TACTUS_KEY_RIGHT_SUPER,

    TACTUS_KEY_MINUS = 63,
    TACTUS_KEY_EQUAL,
    TACTUS_KEY_LEFT_BRACKET,
    TACTUS_KEY_RIGHT_BRACKET,
    TACTUS_KEY_BACKSLASH,
    TACTUS_KEY_SEMICOLON,
    TACTUS_KEY_APOSTROPHE,
    TACTUS_KEY_GRAVE,
    TACTUS_KEY_COMMA,
    TACTUS_KEY_PERIOD,
    TACTUS_KEY_SLASH,

    TACTUS_KEY_INSERT = 74,
    TACTUS_KEY_DELETE,
    TACTUS_KEY_HOME,
    TACTUS_KEY_END,
    TACTUS_KEY_PAGE_UP,
    TACTUS_KEY_PAGE_DOWN,
    TACTUS_KEY_UP,
    TACTUS_KEY_DOWN,
    TACTUS_KEY_LEFT,
    TACTUS_KEY_RIGHT,

    TACTUS_KEY_KP_0 = 84,
    TACTUS_KEY_KP_1,
    TACTUS_KEY_KP_2,
    TACTUS_KEY_KP_3,
    TACTUS_KEY_KP_4,
    TACTUS_KEY_KP_5,
    TACTUS_KEY_KP_6,
    TACTUS_KEY_KP_7,
    TACTUS_KEY_KP_8,
    TACTUS_KEY_KP_9,
    TACTUS_KEY_KP_DECIMAL,
    TACTUS_KEY_KP_DIVIDE,
    TACTUS_KEY_KP_MULTIPLY,
    TACTUS_KEY_KP_SUBTRACT,
    TACTUS_KEY_KP_ADD,
    TACTUS_KEY_KP_ENTER,
    TACTUS_KEY_NUM_LOCK,

    TACTUS_KEY_PRINT_SCREEN = 101,
    TACTUS_KEY_SCROLL_LOCK,
    TACTUS_KEY_PAUSE,
    TACTUS_KEY_MENU,

    TACTUS_KEY_MOUSE_LEFT = 120,
    TACTUS_KEY_MOUSE_RIGHT,
    TACTUS_KEY_MOUSE_MIDDLE,
    TACTUS_KEY_MOUSE_BACK,
    TACTUS_KEY_MOUSE_FORWARD,

    TACTUS_KEY_COUNT = 125
} tactus_key;

typedef struct tactus_event {
    uint64_t timestamp_ns; /* monotonic, same clock as tactus_now_ns() */
    uint32_t type;         /* tactus_event_type */
    uint32_t code;         /* tactus_key, or 0 for motion/wheel */
    int32_t  value;        /* down/up (1/0), dx, or wheel vertical delta */
    int32_t  value_y;      /* second axis: dy for motion, horizontal wheel
                              delta, else 0 */
    uint32_t flags;        /* TACTUS_EVENT_FLAG_* */
} tactus_event;

/* Non-zero for a key/button press event. */
static inline int tactus_event_is_down(const tactus_event *event) {
    return event != NULL &&
           (event->type == TACTUS_EVENT_KEY ||
            event->type == TACTUS_EVENT_MOUSE_BUTTON) &&
           event->value != 0;
}

/* Non-zero for a key/button release event. */
static inline int tactus_event_is_up(const tactus_event *event) {
    return event != NULL &&
           (event->type == TACTUS_EVENT_KEY ||
            event->type == TACTUS_EVENT_MOUSE_BUTTON) &&
           event->value == 0;
}

/* Non-zero for a release generated by capture loss or focus loss. */
static inline int tactus_event_is_synthetic(const tactus_event *event) {
    return event != NULL &&
           (event->flags & TACTUS_EVENT_FLAG_SYNTHETIC) != 0;
}

typedef struct tactus_capabilities {
    tactus_backend backend;
    uint32_t flags;
    const char *backend_name;
    const char *unavailable_reason; /* non-NULL when backend == NONE */
} tactus_capabilities;

/*
 * Create and start an input handle.
 *
 * AUTO selects the target's platform backend (never FAKE). An unavailable or
 * failed backend still returns a handle reporting TACTUS_BACKEND_NONE with a
 * non-NULL unavailable_reason, so callers can fall back to their own input
 * path. An explicit backend compiled for this target that fails to initialize
 * behaves the same way. An invalid enum value, an uncompiled explicit backend,
 * or allocation/thread-start failure returns NULL.
 */
tactus *tactus_create(tactus_backend requested);

/* Stop and join the input thread, release backend resources, and free input. */
void tactus_destroy(tactus *input);

/* Immutable capabilities; valid until tactus_destroy. NULL input returns NULL. */
const tactus_capabilities *tactus_capabilities_get(const tactus *input);

/* Stable uppercase key/button name, e.g. "W", "F1", "MOUSE_LEFT". Out-of-range
 * or unmapped keys return "UNKNOWN". */
const char *tactus_key_name(tactus_key key);

/*
 * Update focus/capture gating from one thread. Events are emitted only while
 * both focused and captured are non-zero. Losing either synthesizes release
 * events for held keys/buttons; entering both flushes stale OS events. State
 * changes wake the input thread; an unchanged state is a no-op. Returns 0 on
 * success, -1 if input is NULL.
 */
int tactus_set_capture(tactus *input, int focused, int captured);

/*
 * Drain up to capacity events oldest-first. Single consumer only; never
 * allocates. NULL input or output/capacity 0 returns 0. On ring overflow the
 * oldest buffered events are dropped to preserve the newest edges and counted
 * by tactus_dropped_count.
 */
size_t tactus_drain(tactus *input, tactus_event *out, size_t capacity);

/* Number of events dropped by ring overflow so far. */
uint64_t tactus_dropped_count(const tactus *input);

/* Monotonic clock in nanoseconds shared by all event timestamps. */
uint64_t tactus_now_ns(void);

#ifdef __cplusplus
}
#endif

#endif /* TACTUS_H */
