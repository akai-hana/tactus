/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus core: public API, lock-free SPSC ring, input thread lifecycle,
 * monotonic clock, capture gating, and synthetic release generation.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tactus_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <errno.h>
#include <mach/mach_time.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#else
#include <errno.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#endif

/* ------------------------------------------------------------------------- */
/* Monotonic clock                                                           */
/* ------------------------------------------------------------------------- */

static _Atomic int test_clock_active;
static _Atomic uint64_t test_clock_ns;

void tactus_test_clock_set(uint64_t ns) {
    atomic_store_explicit(&test_clock_ns, ns, memory_order_release);
    atomic_store_explicit(&test_clock_active, 1, memory_order_release);
}

void tactus_test_clock_clear(void) {
    atomic_store_explicit(&test_clock_active, 0, memory_order_release);
}

uint64_t tactus_now_ns(void) {
    if (atomic_load_explicit(&test_clock_active, memory_order_acquire)) {
        return atomic_load_explicit(&test_clock_ns, memory_order_acquire);
    }
#ifdef _WIN32
    static _Atomic uint64_t qpc_freq;
    static _Atomic uint64_t qpc_mul;
    uint64_t f = atomic_load_explicit(&qpc_freq, memory_order_acquire);
    if (f == 0) {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        f = (uint64_t)freq.QuadPart;
        const uint64_t mul = (f != 0 && 1000000000ull % f == 0)
            ? 1000000000ull / f
            : 0;
        atomic_store_explicit(&qpc_mul, mul, memory_order_relaxed);
        atomic_store_explicit(&qpc_freq, f, memory_order_release);
    }
    if (f == 0) return 0;
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    const uint64_t c = (uint64_t)counter.QuadPart;
    const uint64_t mul = atomic_load_explicit(&qpc_mul, memory_order_relaxed);
    if (mul != 0) return c * mul;
    const uint64_t sec = c / f;
    const uint64_t rem = c % f;
    return sec * 1000000000ull + (rem * 1000000000ull) / f;
#elif defined(__APPLE__)
    static _Atomic uint64_t timebase_numer;
    static _Atomic uint64_t timebase_denom;
    uint64_t denom = atomic_load_explicit(&timebase_denom, memory_order_acquire);
    if (denom == 0) {
        mach_timebase_info_data_t info;
        if (mach_timebase_info(&info) != KERN_SUCCESS || info.denom == 0) {
            return 0;
        }
        atomic_store_explicit(
            &timebase_numer, (uint64_t)info.numer, memory_order_relaxed);
        atomic_store_explicit(
            &timebase_denom, (uint64_t)info.denom, memory_order_release);
        denom = (uint64_t)info.denom;
    }
    const uint64_t numer =
        atomic_load_explicit(&timebase_numer, memory_order_relaxed);
    const uint64_t ticks = (uint64_t)mach_absolute_time();
    if (numer == denom) return ticks;
    return (ticks / denom) * numer + ((ticks % denom) * numer) / denom;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

/* ------------------------------------------------------------------------- */
/* Lock-free SPSC ring (drop-oldest overflow)                                */
/* ------------------------------------------------------------------------- */

void tactus_ring_init(tactus_ring *ring) {
    atomic_init(&ring->head, 0);
    atomic_init(&ring->tail, 0);
    atomic_init(&ring->dropped, 0);
    for (size_t i = 0; i < TACTUS_RING_CAPACITY; ++i) {
        atomic_init(&ring->slots[i].stamp, 0);
    }
}

void tactus_ring_push(tactus_ring *ring, const tactus_event *event) {
    uint64_t head = atomic_load_explicit(&ring->head, memory_order_relaxed);
    uint64_t tail = atomic_load_explicit(&ring->tail, memory_order_acquire);

    while (head - tail >= TACTUS_RING_CAPACITY) {
        uint64_t expected = tail;
        if (atomic_compare_exchange_strong_explicit(
                &ring->tail,
                &expected,
                tail + 1,
                memory_order_acq_rel,
                memory_order_acquire)) {
            atomic_fetch_add_explicit(&ring->dropped, 1, memory_order_relaxed);
            tail += 1;
        } else {
            /* A spurious-free strong CAS only fails if the consumer advanced
             * tail, which frees a slot and ends the loop. */
            tail = expected;
        }
    }

    tactus_ring_slot *slot = &ring->slots[head & TACTUS_RING_MASK];
    slot->event = *event;
    atomic_store_explicit(&slot->stamp, head + 1, memory_order_release);
    atomic_store_explicit(&ring->head, head + 1, memory_order_release);
}

size_t tactus_ring_drain(tactus_ring *ring, tactus_event *out, size_t capacity) {
    size_t count = 0;
    uint64_t tail = atomic_load_explicit(&ring->tail, memory_order_acquire);
    /* Snapshot head once per batch so the producer's head cache line is not
     * reloaded for every event; refresh only when this batch catches up. */
    uint64_t head = atomic_load_explicit(&ring->head, memory_order_acquire);

    while (count < capacity) {
        if (tail >= head) {
            head = atomic_load_explicit(&ring->head, memory_order_acquire);
            if (tail >= head) break;
        }

        /* A stale tail can trail the producer's overflow drops. */
        if (head - tail > TACTUS_RING_CAPACITY) {
            tail = atomic_load_explicit(&ring->tail, memory_order_acquire);
            continue;
        }

        tactus_ring_slot *slot = &ring->slots[tail & TACTUS_RING_MASK];
        if (atomic_load_explicit(&slot->stamp, memory_order_acquire) != tail + 1) {
            tail = atomic_load_explicit(&ring->tail, memory_order_acquire);
            continue;
        }

        out[count] = slot->event;
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&slot->stamp, memory_order_acquire) != tail + 1) {
            /* The slot was overwritten while being copied; retry it. */
            tail = atomic_load_explicit(&ring->tail, memory_order_acquire);
            continue;
        }

        uint64_t expected = tail;
        if (!atomic_compare_exchange_strong_explicit(
                &ring->tail,
                &expected,
                tail + 1,
                memory_order_acq_rel,
                memory_order_acquire)) {
            tail = expected;
            continue;
        }
        ++count;
        ++tail;
    }
    return count;
}

uint64_t tactus_ring_dropped(const tactus_ring *ring) {
    return atomic_load_explicit(&ring->dropped, memory_order_relaxed);
}

/* ------------------------------------------------------------------------- */
/* Capture gating and held-state tracking                                    */
/* ------------------------------------------------------------------------- */

static int core_is_active(const tactus *input) {
    const uint32_t state =
        atomic_load_explicit(&input->capture_state, memory_order_acquire);
    return (state & 3u) == 3u;
}

/* Input thread only: reject events until pending capture-entry work (flush and
 * held-state reset) has completed. */
static int core_accepting_input(const tactus *input) {
    if (!core_is_active(input)) return 0;
    const uint64_t enter_epoch =
        atomic_load_explicit(&input->enter_epoch, memory_order_acquire);
    return enter_epoch == input->seen_enter_epoch;
}

static void release_all_held(tactus *input) {
    const uint64_t timestamp = tactus_now_ns();
    for (unsigned code = 1; code < TACTUS_KEY_COUNT; ++code) {
        const uint8_t kind = input->held_kind[code];
        if (kind == 0) continue;
        input->held_kind[code] = 0;

        const tactus_event event = {
            .timestamp_ns = timestamp,
            .type = kind,
            .code = code,
            .value = 0,
            .value_y = 0,
            .flags = TACTUS_EVENT_FLAG_SYNTHETIC,
        };
        tactus_ring_push(&input->ring, &event);
    }
}

static void core_sync_capture(tactus *input) {
    /* Load state before epochs: set_capture() publishes epoch increments before
     * the capture_state release store, so an acquire load of the new state
     * guarantees subsequent epoch loads observe the matching transitions. */
    const int active = core_is_active(input);
    const uint64_t release_epoch =
        atomic_load_explicit(&input->release_epoch, memory_order_acquire);
    const uint64_t enter_epoch =
        atomic_load_explicit(&input->enter_epoch, memory_order_acquire);
    int released = 0;

    if (release_epoch != input->seen_release_epoch) {
        input->seen_release_epoch = release_epoch;
        release_all_held(input);
        released = 1;
    }

    if (enter_epoch != input->seen_enter_epoch) {
        if (input->ops && input->ops->flush) input->ops->flush(input);
        memset(input->held_kind, 0, sizeof(input->held_kind));
        /* Publish only after flush and held-state reset are complete. */
        input->seen_enter_epoch = enter_epoch;
    }

    if (!released && input->last_active && !active) {
        release_all_held(input);
    }
    input->last_active = active;
}

int tactus_internal_stopping(const tactus *input) {
    return input && atomic_load_explicit(&input->stop, memory_order_acquire);
}

void tactus_internal_submit(
    tactus *input,
    uint64_t timestamp_ns,
    uint32_t type,
    uint32_t code,
    int32_t value,
    int32_t value_y) {
    if (!input || !core_accepting_input(input)) return;
    if (timestamp_ns == 0) timestamp_ns = tactus_now_ns();

    if (type == TACTUS_EVENT_KEY || type == TACTUS_EVENT_MOUSE_BUTTON) {
        value = value != 0 ? 1 : 0;
        if (code > 0 && code < TACTUS_KEY_COUNT) {
            input->held_kind[code] = value != 0 ? (uint8_t)type : 0;
        }
    }

    const tactus_event event = {
        .timestamp_ns = timestamp_ns,
        .type = type,
        .code = code,
        .value = value,
        .value_y = value_y,
        .flags = 0,
    };
    tactus_ring_push(&input->ring, &event);
}

/* ------------------------------------------------------------------------- */
/* Input thread lifecycle                                                    */
/* ------------------------------------------------------------------------- */

static void core_record_unavailable(tactus *input, const char *reason) {
    input->caps.backend = TACTUS_BACKEND_NONE;
    input->caps.flags = 0;
    input->caps.backend_name = "none";
    snprintf(input->reason, sizeof(input->reason), "%s", reason);
    input->caps.unavailable_reason = input->reason;
}

static void thread_yield(void) {
#ifdef _WIN32
    SwitchToThread();
#else
    sched_yield();
#endif
}

static void input_thread_main(tactus *input) {
    char err[TACTUS_REASON_CAPACITY];
    err[0] = '\0';

    if (!input->ops || input->ops->start(input, err, sizeof err) != 0) {
        input->init_ok = 0;
        core_record_unavailable(
            input, err[0] ? err : "backend initialization failed");
        atomic_store_explicit(&input->ready, 1, memory_order_release);
        return;
    }

    input->init_ok = 1;
    input->caps.backend = input->resolved_backend;
    input->caps.flags = input->ops->flags;
    input->caps.backend_name = input->ops->name;
    input->caps.unavailable_reason = NULL;
    atomic_store_explicit(&input->ready, 1, memory_order_release);

    while (!atomic_load_explicit(&input->stop, memory_order_acquire)) {
        core_sync_capture(input);
        if (atomic_load_explicit(&input->stop, memory_order_acquire)) break;
        input->ops->wait(input);
    }

    /* Do not free backend state until destroy's final wake has returned. */
    while (!atomic_load_explicit(&input->wake_done, memory_order_acquire)) {
        thread_yield();
    }
    input->ops->stop(input);
}

#ifdef _WIN32
static DWORD WINAPI input_thread_proc(LPVOID arg) {
    input_thread_main((tactus *)arg);
    return 0;
}
#else
static void *input_thread_proc(void *arg) {
    input_thread_main((tactus *)arg);
    return NULL;
}
#endif

static void startup_sleep(void) {
#ifdef _WIN32
    Sleep(0);
#else
    const struct timespec ts = { .tv_sec = 0, .tv_nsec = 1000000L };
    nanosleep(&ts, NULL);
#endif
}

/* ------------------------------------------------------------------------- */
/* Backend selection                                                         */
/* ------------------------------------------------------------------------- */

static const tactus_backend_ops *find_explicit_backend(
    tactus_backend requested,
    tactus_backend *resolved,
    int *supported) {
    *supported = 1;
    *resolved = requested;
    switch (requested) {
        case TACTUS_BACKEND_FAKE:
            return &tactus_fake_ops;
#ifdef TACTUS_HAS_X11
        case TACTUS_BACKEND_X11_XI2:
            return &tactus_x11_ops;
#else
        case TACTUS_BACKEND_X11_XI2:
            *supported = 0;
            return NULL;
#endif
#ifdef TACTUS_HAS_EVDEV
        case TACTUS_BACKEND_EVDEV:
            return &tactus_evdev_ops;
#else
        case TACTUS_BACKEND_EVDEV:
            *supported = 0;
            return NULL;
#endif
#ifdef TACTUS_HAS_WIN32
        case TACTUS_BACKEND_WIN32:
            return &tactus_win32_ops;
#else
        case TACTUS_BACKEND_WIN32:
            *supported = 0;
            return NULL;
#endif
#ifdef TACTUS_HAS_MACOS
        case TACTUS_BACKEND_MACOS_HID:
            return &tactus_macos_ops;
#else
        case TACTUS_BACKEND_MACOS_HID:
            *supported = 0;
            return NULL;
#endif
#ifdef TACTUS_HAS_WAYLAND
        case TACTUS_BACKEND_WAYLAND:
            return &tactus_wayland_ops;
#else
        case TACTUS_BACKEND_WAYLAND:
            *supported = 0;
            return NULL;
#endif
        default:
            *supported = 0;
            return NULL;
    }
}

#if !defined(TACTUS_HAS_MACOS) && !defined(TACTUS_HAS_WIN32) && \
    (defined(TACTUS_HAS_WAYLAND) || defined(TACTUS_HAS_X11))
static int env_is_set(const char *name) {
    const char *value = getenv(name);
    return value != NULL && value[0] != '\0';
}
#endif

static const tactus_backend_ops *find_auto_backend(tactus_backend *resolved) {
#if defined(TACTUS_HAS_MACOS)
    *resolved = TACTUS_BACKEND_MACOS_HID;
    return &tactus_macos_ops;
#elif defined(TACTUS_HAS_WIN32)
    *resolved = TACTUS_BACKEND_WIN32;
    return &tactus_win32_ops;
#else
    /* On Linux/Unix prefer the backend matching the active display server.
     * Wayland sessions often also export DISPLAY for XWayland, so check
     * WAYLAND_DISPLAY first. Fall back to evdev on console/headless systems. */
#if defined(TACTUS_HAS_WAYLAND)
    if (env_is_set("WAYLAND_DISPLAY")) {
        *resolved = TACTUS_BACKEND_WAYLAND;
        return &tactus_wayland_ops;
    }
#endif
#if defined(TACTUS_HAS_X11)
    if (env_is_set("DISPLAY")) {
        *resolved = TACTUS_BACKEND_X11_XI2;
        return &tactus_x11_ops;
    }
#endif
#if defined(TACTUS_HAS_EVDEV)
    *resolved = TACTUS_BACKEND_EVDEV;
    return &tactus_evdev_ops;
#elif defined(TACTUS_HAS_WAYLAND)
    *resolved = TACTUS_BACKEND_WAYLAND;
    return &tactus_wayland_ops;
#elif defined(TACTUS_HAS_X11)
    *resolved = TACTUS_BACKEND_X11_XI2;
    return &tactus_x11_ops;
#else
    (void)resolved;
    return NULL;
#endif
#endif
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

tactus *tactus_create(tactus_backend requested) {
    const tactus_backend_ops *ops = NULL;
    tactus_backend resolved = TACTUS_BACKEND_NONE;

    if (requested == TACTUS_BACKEND_AUTO) {
        ops = find_auto_backend(&resolved);
    } else if (requested != TACTUS_BACKEND_NONE) {
        int supported = 0;
        ops = find_explicit_backend(requested, &resolved, &supported);
        if (!supported) return NULL;
    }

    tactus *input = (tactus *)malloc(sizeof(*input));
    if (!input) return NULL;

    input->caps = (tactus_capabilities){
        .backend = TACTUS_BACKEND_NONE,
        .flags = 0,
        .backend_name = "none",
        .unavailable_reason = NULL,
    };
    input->reason[0] = '\0';
    input->ops = ops;
    input->backend = NULL;
    input->resolved_backend = resolved;
    tactus_ring_init(&input->ring);

    atomic_init(&input->capture_state, 0);
    atomic_init(&input->release_epoch, 0);
    atomic_init(&input->enter_epoch, 0);

    memset(input->held_kind, 0, sizeof(input->held_kind));
    input->last_active = 0;
    input->seen_release_epoch = 0;
    input->seen_enter_epoch = 0;

    atomic_init(&input->stop, 0);
    atomic_init(&input->ready, 0);
    atomic_init(&input->wake_done, 0);
    input->init_ok = 0;

#ifdef _WIN32
    input->thread = NULL;
#else
    input->thread_started = 0;
#endif

    if (!ops) {
        core_record_unavailable(
            input,
            requested == TACTUS_BACKEND_NONE
                ? "raw input disabled (TACTUS_BACKEND_NONE requested)"
                : "no raw input backend compiled for this target");
        return input;
    }

#ifdef _WIN32
    input->thread = CreateThread(NULL, 0, input_thread_proc, input, 0, NULL);
    if (!input->thread) {
        input->ops = NULL;
        core_record_unavailable(input, "failed to start input thread");
        return input;
    }
#else
    const int rc = pthread_create(&input->thread, NULL, input_thread_proc, input);
    if (rc != 0) {
        input->ops = NULL;
        char reason[64];
        snprintf(reason, sizeof reason, "failed to start input thread (%d)", rc);
        core_record_unavailable(input, reason);
        return input;
    }
    input->thread_started = 1;
#endif

    while (!atomic_load_explicit(&input->ready, memory_order_acquire)) {
        startup_sleep();
    }
    return input;
}

void tactus_destroy(tactus *input) {
    if (!input) return;

    atomic_store_explicit(&input->stop, 1, memory_order_release);
    if (input->ops && input->init_ok) {
        input->ops->wake(input);
        atomic_store_explicit(&input->wake_done, 1, memory_order_release);
    }
    if (input->ops) {
#ifdef _WIN32
        if (input->thread) {
            WaitForSingleObject((HANDLE)input->thread, INFINITE);
            CloseHandle((HANDLE)input->thread);
        }
#else
        if (input->thread_started) {
            pthread_join(input->thread, NULL);
        }
#endif
    }
    free(input);
}

const tactus_capabilities *tactus_capabilities_get(const tactus *input) {
    return input ? &input->caps : NULL;
}

const char *tactus_key_name(tactus_key key) {
    static const char *const letters[] = {
        "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
        "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z"
    };
    static const char *const digits[] = {
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9"
    };
    static const char *const function_keys[] = {
        "F1", "F2", "F3", "F4", "F5", "F6",
        "F7", "F8", "F9", "F10", "F11", "F12"
    };
    static const char *const keypad_digits[] = {
        "KP_0", "KP_1", "KP_2", "KP_3", "KP_4",
        "KP_5", "KP_6", "KP_7", "KP_8", "KP_9"
    };

    const unsigned code = (unsigned)key;
    if (code >= TACTUS_KEY_A && code <= TACTUS_KEY_Z) {
        return letters[code - TACTUS_KEY_A];
    }
    if (code >= TACTUS_KEY_0 && code <= TACTUS_KEY_9) {
        return digits[code - TACTUS_KEY_0];
    }
    if (code >= TACTUS_KEY_F1 && code <= TACTUS_KEY_F12) {
        return function_keys[code - TACTUS_KEY_F1];
    }
    if (code >= TACTUS_KEY_KP_0 && code <= TACTUS_KEY_KP_9) {
        return keypad_digits[code - TACTUS_KEY_KP_0];
    }

    switch (code) {
    case TACTUS_KEY_ESCAPE: return "ESCAPE";
    case TACTUS_KEY_TAB: return "TAB";
    case TACTUS_KEY_CAPS_LOCK: return "CAPS_LOCK";
    case TACTUS_KEY_BACKSPACE: return "BACKSPACE";
    case TACTUS_KEY_ENTER: return "ENTER";
    case TACTUS_KEY_SPACE: return "SPACE";
    case TACTUS_KEY_LEFT_SHIFT: return "LEFT_SHIFT";
    case TACTUS_KEY_RIGHT_SHIFT: return "RIGHT_SHIFT";
    case TACTUS_KEY_LEFT_CONTROL: return "LEFT_CONTROL";
    case TACTUS_KEY_RIGHT_CONTROL: return "RIGHT_CONTROL";
    case TACTUS_KEY_LEFT_ALT: return "LEFT_ALT";
    case TACTUS_KEY_RIGHT_ALT: return "RIGHT_ALT";
    case TACTUS_KEY_LEFT_SUPER: return "LEFT_SUPER";
    case TACTUS_KEY_RIGHT_SUPER: return "RIGHT_SUPER";
    case TACTUS_KEY_MINUS: return "MINUS";
    case TACTUS_KEY_EQUAL: return "EQUAL";
    case TACTUS_KEY_LEFT_BRACKET: return "LEFT_BRACKET";
    case TACTUS_KEY_RIGHT_BRACKET: return "RIGHT_BRACKET";
    case TACTUS_KEY_BACKSLASH: return "BACKSLASH";
    case TACTUS_KEY_SEMICOLON: return "SEMICOLON";
    case TACTUS_KEY_APOSTROPHE: return "APOSTROPHE";
    case TACTUS_KEY_GRAVE: return "GRAVE";
    case TACTUS_KEY_COMMA: return "COMMA";
    case TACTUS_KEY_PERIOD: return "PERIOD";
    case TACTUS_KEY_SLASH: return "SLASH";
    case TACTUS_KEY_INSERT: return "INSERT";
    case TACTUS_KEY_DELETE: return "DELETE";
    case TACTUS_KEY_HOME: return "HOME";
    case TACTUS_KEY_END: return "END";
    case TACTUS_KEY_PAGE_UP: return "PAGE_UP";
    case TACTUS_KEY_PAGE_DOWN: return "PAGE_DOWN";
    case TACTUS_KEY_UP: return "UP";
    case TACTUS_KEY_DOWN: return "DOWN";
    case TACTUS_KEY_LEFT: return "LEFT";
    case TACTUS_KEY_RIGHT: return "RIGHT";
    case TACTUS_KEY_KP_DECIMAL: return "KP_DECIMAL";
    case TACTUS_KEY_KP_DIVIDE: return "KP_DIVIDE";
    case TACTUS_KEY_KP_MULTIPLY: return "KP_MULTIPLY";
    case TACTUS_KEY_KP_SUBTRACT: return "KP_SUBTRACT";
    case TACTUS_KEY_KP_ADD: return "KP_ADD";
    case TACTUS_KEY_KP_ENTER: return "KP_ENTER";
    case TACTUS_KEY_NUM_LOCK: return "NUM_LOCK";
    case TACTUS_KEY_PRINT_SCREEN: return "PRINT_SCREEN";
    case TACTUS_KEY_SCROLL_LOCK: return "SCROLL_LOCK";
    case TACTUS_KEY_PAUSE: return "PAUSE";
    case TACTUS_KEY_MENU: return "MENU";
    case TACTUS_KEY_MOUSE_LEFT: return "MOUSE_LEFT";
    case TACTUS_KEY_MOUSE_RIGHT: return "MOUSE_RIGHT";
    case TACTUS_KEY_MOUSE_MIDDLE: return "MOUSE_MIDDLE";
    case TACTUS_KEY_MOUSE_BACK: return "MOUSE_BACK";
    case TACTUS_KEY_MOUSE_FORWARD: return "MOUSE_FORWARD";
    default: return "UNKNOWN";
    }
}

int tactus_set_capture(tactus *input, int focused, int captured) {
    if (!input) return -1;

    const uint32_t old_state =
        atomic_load_explicit(&input->capture_state, memory_order_acquire);
    const uint32_t new_state =
        (focused ? 1u : 0u) | (captured ? 2u : 0u);
    if (old_state == new_state) return 0;

    const int old_active = (old_state & 3u) == 3u;
    const int new_active = (new_state & 3u) == 3u;

    if (old_active && !new_active) {
        atomic_fetch_add_explicit(&input->release_epoch, 1, memory_order_acq_rel);
    }
    if (!old_active && new_active) {
        atomic_fetch_add_explicit(&input->enter_epoch, 1, memory_order_acq_rel);
    }

    atomic_store_explicit(&input->capture_state, new_state, memory_order_release);
    if (input->ops && input->init_ok) {
        input->ops->wake(input);
    }
    return 0;
}

size_t tactus_drain(tactus *input, tactus_event *out, size_t capacity) {
    if (!input || !out || capacity == 0) return 0;
    return tactus_ring_drain(&input->ring, out, capacity);
}

uint64_t tactus_dropped_count(const tactus *input) {
    if (!input) return 0;
    return tactus_ring_dropped(&input->ring);
}
