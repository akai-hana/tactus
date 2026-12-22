/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus - portable raw input acquisition for real-time games.
 *
 * Tactus owns OS raw input devices, a dedicated input thread, timestamped
 * normalized events, a lock-free single-producer/single-consumer ring, and
 * focus/capture gating with synthetic release generation. It owns no gameplay
 * policy: bindings, action mapping, SOCD, simulation ticks, and rendering stay
 * in the consuming game.
 *
 * Threading summary:
 *   - tactus_create/destroy: one owner (game startup/shutdown).
 *   - tactus_set_capture: safe from the main/window thread; when it changes
 *     the focus/capture state it wakes the input thread so releases/flushes
 *     happen promptly. Calling it with the current state is a no-op.
 *   - tactus_drain: single consumer (simulation/input service thread).
 *   - tactus_dropped_count: safe from any thread (approximate snapshot).
 *   - tactus_now_ns: safe from any thread, same clock as event timestamps.
 *   - capabilities returned by tactus_capabilities_get are immutable after
 *     tactus_create returns.
 *
 * Units:
 *   - timestamps: monotonic nanoseconds on the same clock as tactus_now_ns().
 *   - mouse motion: relative, unaccelerated raw device counts. Positive dx is
 *     right, positive dy is down. X11/XInput2 reports raw_values in device
 *     units rounded to nearest integer and ignores absolute devices. Win32
 *     reports lLastX/lLastY raw mouse units (absolute/tablet reports are not
 *     emitted as relative motion).
 *   - wheel: 120 units per detent (matching Windows WHEEL_DELTA). Positive
 *     value is up/away from the user; positive value_y is right. X11 maps
 *     buttons 4/5 to +120/-120 vertical and 6/7 to -120/+120 horizontal.
 *     Win32 emits the RAWMOUSE wheel delta directly.
 *   - keys/buttons: portable tactus_key values. Keyboard keys are named by
 *     their unshifted key symbol in the active keyboard layout; backends map
 *     native keycodes/key symbols to these names. Unmapped layout symbols are
 *     reported as TACTUS_KEY_UNKNOWN. Key codes are layout-dependent, not
 *     physical key positions.
 */
#ifndef TACTUS_H
#define TACTUS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tactus tactus;

typedef enum tactus_backend {
    TACTUS_BACKEND_NONE = 0,
    TACTUS_BACKEND_AUTO = 1,       /* request only: choose best compiled backend */
    TACTUS_BACKEND_X11_XI2 = 2,
    TACTUS_BACKEND_EVDEV = 3,      /* reserved, not implemented */
    TACTUS_BACKEND_WIN32 = 4,
    TACTUS_BACKEND_MACOS_HID = 5,  /* reserved, not implemented */
    TACTUS_BACKEND_FAKE = 6        /* deterministic test backend */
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

/*
 * Portable normalized key/button codes. Keyboard codes cover the common
 * keyboard; mouse buttons are namespaced at the end. UNKNOWN is reported for
 * native codes that do not map rather than silently aliasing another key.
 */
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

typedef struct tactus_capabilities {
    tactus_backend backend;
    uint32_t flags;
    const char *backend_name;
    const char *unavailable_reason; /* non-NULL when backend == NONE */
} tactus_capabilities;

/*
 * Create and start an input handle.
 *
 * TACTUS_BACKEND_AUTO selects the first compiled platform backend that
 * initializes and never selects TACTUS_BACKEND_FAKE. It returns a handle even
 * when no backend is available; capabilities then report TACTUS_BACKEND_NONE
 * and a non-NULL unavailable_reason, and the game should use its own fallback
 * input path. TACTUS_BACKEND_FAKE is always available for deterministic tests.
 *
 * An explicit backend that is compiled for this target but cannot initialize
 * also returns a handle reporting NONE and the reason. An invalid enum value
 * or an explicit backend that is not compiled into this target returns NULL.
 * Allocation/thread-start failure returns NULL.
 */
tactus *tactus_create(tactus_backend requested);

/* Stop and join the input thread, release OS resources, and free the handle. */
void tactus_destroy(tactus *input);

/* Immutable capabilities; valid until tactus_destroy. NULL is safe. */
const tactus_capabilities *tactus_capabilities_get(const tactus *input);

/*
 * Update focus/capture gating from the main/window thread. Gameplay events are
 * emitted only while both focused and captured are non-zero. Losing capture or
 * focus synthesizes release events for held keys/buttons. Entering capture
 * flushes stale OS events. When the state changes, this function wakes the
 * input thread so the transition is handled promptly; an unchanged state is a
 * no-op. Returns 0 on success, -1 if input is NULL.
 */
int tactus_set_capture(tactus *input, int focused, int captured);

/*
 * Drain up to capacity events in timestamp order. Single consumer only.
 * Never allocates. NULL input or output/capacity 0 returns 0. If the fixed ring
 * overflows, the oldest buffered events are dropped to preserve the newest
 * edges and counted by tactus_dropped_count.
 */
size_t tactus_drain(tactus *input, tactus_event *out, size_t capacity);

/* Number of events dropped due to ring overflow so far. */
uint64_t tactus_dropped_count(const tactus *input);

/* Monotonic clock in nanoseconds shared by all event timestamps. */
uint64_t tactus_now_ns(void);

#ifdef __cplusplus
}
#endif

#endif /* TACTUS_H */
