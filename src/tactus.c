/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus core: public API, lock-free SPSC ring, input thread lifecycle,
 * monotonic clock, focus/capture gating, held-state tracking, and synthetic
 * release generation.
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
    static _Atomic int freq_ready;
    static LARGE_INTEGER freq;
    if (!atomic_load_explicit(&freq_ready, memory_order_acquire)) {
        QueryPerformanceFrequency(&freq);
        atomic_store_explicit(&freq_ready, 1, memory_order_release);
    }
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    const uint64_t f = (uint64_t)freq.QuadPart;
    const uint64_t c = (uint64_t)counter.QuadPart;
    const uint64_t sec = c / f;
    const uint64_t rem = c % f;
    return sec * 1000000000ull + (rem * 1000000000ull) / f;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

/* ------------------------------------------------------------------------- */
/* Lock-free SPSC ring (drop-oldest overflow)                                */
/* ------------------------------------------------------------------------- */

void tactus_ring_push(tactus_ring *ring, const tactus_event *event) {
    uint64_t head = atomic_load_explicit(&ring->head, memory_order_relaxed);
    uint64_t tail = atomic_load_explicit(&ring->tail, memory_order_acquire);

    while (head - tail >= TACTUS_RING_CAPACITY) {
        uint64_t expected = tail;
        if (atomic_compare_exchange_weak_explicit(
                &ring->tail,
                &expected,
                expected + 1,
                memory_order_acq_rel,
                memory_order_acquire)) {
            atomic_fetch_add_explicit(&ring->dropped, 1, memory_order_relaxed);
            tail = expected + 1;
        } else {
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
    while (count < capacity) {
        uint64_t tail = atomic_load_explicit(&ring->tail, memory_order_acquire);
        uint64_t head = atomic_load_explicit(&ring->head, memory_order_acquire);
        if (tail == head) break;

        /* The producer may have dropped this slot to make room; retry. */
        if (head - tail > TACTUS_RING_CAPACITY) continue;

        tactus_ring_slot *slot = &ring->slots[tail & TACTUS_RING_MASK];
        if (atomic_load_explicit(&slot->stamp, memory_order_acquire) != tail + 1) {
            continue;
        }

        tactus_event event = slot->event;
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&slot->stamp, memory_order_acquire) != tail + 1) {
            continue;
        }

        uint64_t expected = tail;
        if (!atomic_compare_exchange_strong_explicit(
                &ring->tail,
                &expected,
                tail + 1,
                memory_order_acq_rel,
                memory_order_acquire)) {
            continue;
        }

        out[count++] = event;
    }
    return count;
}

uint64_t tactus_ring_dropped(const tactus_ring *ring) {
    return atomic_load_explicit(&ring->dropped, memory_order_relaxed);
}

/* ------------------------------------------------------------------------- */
/* Core state (input thread)                                                 */
/* ------------------------------------------------------------------------- */

static int core_is_active(const tactus *input) {
    uint32_t state = atomic_load_explicit(&input->capture_state, memory_order_acquire);
    return (state & 3u) == 3u;
}

static void release_all_held(tactus *input) {
    uint64_t timestamp = tactus_now_ns();
    for (unsigned code = 1; code < TACTUS_KEY_COUNT; ++code) {
        uint8_t kind = input->held_kind[code];
        if (kind == 0) continue;
        input->held_kind[code] = 0;

        tactus_event event;
        event.timestamp_ns = timestamp;
        event.type = kind;
        event.code = code;
        event.value = 0;
        event.value_y = 0;
        event.flags = TACTUS_EVENT_FLAG_SYNTHETIC;
        tactus_ring_push(&input->ring, &event);
    }
}

static void core_sync_capture(tactus *input) {
    uint64_t release_epoch = atomic_load_explicit(&input->release_epoch, memory_order_acquire);
    uint64_t enter_epoch = atomic_load_explicit(&input->enter_epoch, memory_order_acquire);
    int active = core_is_active(input);

    if (release_epoch != input->seen_release_epoch) {
        input->seen_release_epoch = release_epoch;
        release_all_held(input);
    }

    if (enter_epoch != input->seen_enter_epoch) {
        input->seen_enter_epoch = enter_epoch;
        if (input->ops && input->ops->flush) input->ops->flush(input);
        /* Starting capture begins from a clean held state. */
        memset(input->held_kind, 0, sizeof(input->held_kind));
    }

    if (input->last_active && !active) {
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
    if (!input) return;
    if (!core_is_active(input)) return;

    if (timestamp_ns == 0) timestamp_ns = tactus_now_ns();

    if (type == TACTUS_EVENT_KEY || type == TACTUS_EVENT_MOUSE_BUTTON) {
        value = value != 0 ? 1 : 0;
        if (code > 0 && code < TACTUS_KEY_COUNT) {
            input->held_kind[code] = value != 0 ? (uint8_t)type : 0;
        }
    }

    tactus_event event;
    event.timestamp_ns = timestamp_ns;
    event.type = type;
    event.code = code;
    event.value = value;
    event.value_y = value_y;
    event.flags = 0;
    tactus_ring_push(&input->ring, &event);
}

/* ------------------------------------------------------------------------- */
/* Input thread lifecycle                                                    */
/* ------------------------------------------------------------------------- */

static void input_thread_main(tactus *input) {
    char err[TACTUS_REASON_CAPACITY];
    err[0] = '\0';

    if (!input->ops || input->ops->start(input, err, sizeof err) != 0) {
        input->init_ok = 0;
        snprintf(input->init_error, sizeof input->init_error, "%s",
                 err[0] ? err : "backend initialization failed");
        input->caps.backend = TACTUS_BACKEND_NONE;
        input->caps.flags = 0;
        input->caps.backend_name = "none";
        snprintf(input->reason, sizeof input->reason, "%s", input->init_error);
        input->caps.unavailable_reason = input->reason;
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
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 1000000L; /* 1 ms; only during startup waiting for backend init */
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
#ifdef TACTUS_HAS_WIN32
        case TACTUS_BACKEND_WIN32:
            return &tactus_win32_ops;
#else
        case TACTUS_BACKEND_WIN32:
            *supported = 0;
            return NULL;
#endif
        default:
            *supported = 0;
            return NULL;
    }
}

static const tactus_backend_ops *find_auto_backend(tactus_backend *resolved) {
#ifdef TACTUS_HAS_X11
    *resolved = TACTUS_BACKEND_X11_XI2;
    return &tactus_x11_ops;
#elif defined(TACTUS_HAS_WIN32)
    *resolved = TACTUS_BACKEND_WIN32;
    return &tactus_win32_ops;
#else
    (void)resolved;
    return NULL;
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
    } else if (requested == TACTUS_BACKEND_NONE) {
        ops = NULL;
    } else {
        int supported = 0;
        ops = find_explicit_backend(requested, &resolved, &supported);
        if (!supported) return NULL;
    }

    tactus *input = (tactus *)calloc(1, sizeof(*input));
    if (!input) return NULL;

    atomic_init(&input->capture_state, 0);
    atomic_init(&input->release_epoch, 0);
    atomic_init(&input->enter_epoch, 0);
    atomic_init(&input->stop, 0);
    atomic_init(&input->ready, 0);
    atomic_init(&input->ring.head, 0);
    atomic_init(&input->ring.tail, 0);
    atomic_init(&input->ring.dropped, 0);
    for (size_t i = 0; i < TACTUS_RING_CAPACITY; ++i) {
        atomic_init(&input->ring.slots[i].stamp, 0);
    }

    input->caps.backend = TACTUS_BACKEND_NONE;
    input->caps.flags = 0;
    input->caps.backend_name = "none";
    input->ops = ops;
    input->resolved_backend = resolved;

    if (!ops) {
        const char *reason = requested == TACTUS_BACKEND_NONE
            ? "raw input disabled (TACTUS_BACKEND_NONE requested)"
            : "no raw input backend compiled for this target";
        snprintf(input->reason, sizeof input->reason, "%s", reason);
        input->caps.unavailable_reason = input->reason;
        return input;
    }

#ifdef _WIN32
    input->thread = CreateThread(NULL, 0, input_thread_proc, input, 0, NULL);
    if (!input->thread) {
        input->ops = NULL;
        snprintf(input->reason, sizeof input->reason, "failed to start input thread");
        input->caps.unavailable_reason = input->reason;
        return input;
    }
#else
    int rc = pthread_create(&input->thread, NULL, input_thread_proc, input);
    if (rc != 0) {
        input->ops = NULL;
        snprintf(input->reason, sizeof input->reason, "failed to start input thread (%d)", rc);
        input->caps.unavailable_reason = input->reason;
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
    if (input->ops) {
        if (input->init_ok) {
            input->ops->wake(input);
        }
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

int tactus_set_capture(tactus *input, int focused, int captured) {
    if (!input) return -1;

    uint32_t old_state = atomic_load_explicit(&input->capture_state, memory_order_acquire);
    uint32_t new_state = (focused ? 1u : 0u) | (captured ? 2u : 0u);
    if (old_state == new_state) return 0;

    int old_active = (old_state & 3u) == 3u;
    int new_active = (new_state & 3u) == 3u;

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
