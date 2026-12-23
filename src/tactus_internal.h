/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Internal contract shared by the core, platform backends, and tests.
 * Not installed; public callers use tactus.h.
 */
#ifndef TACTUS_INTERNAL_H
#define TACTUS_INTERNAL_H

#include "tactus.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#ifndef _WIN32
#include <pthread.h>
#endif

#define TACTUS_RING_CAPACITY 2048u
#define TACTUS_RING_MASK (TACTUS_RING_CAPACITY - 1u)
#define TACTUS_REASON_CAPACITY 256u

#if defined(_MSC_VER)
#define TACTUS_ALIGNAS(n) __declspec(align(n))
#else
#define TACTUS_ALIGNAS(n) _Alignas(n)
#endif

/*
 * Lock-free SPSC ring with drop-oldest overflow.
 *
 * Invariants:
 *   - head and tail are monotonic counters; head - tail is the event count.
 *   - The producer owns head and writes slots. The consumer owns tail except
 *     when the producer drops the oldest slot on overflow.
 *   - slot->stamp equals write_index + 1 once the slot's event is published.
 *   - head and tail sit on separate cache lines to avoid false sharing.
 */
typedef struct tactus_ring_slot {
    tactus_event event;
    _Atomic uint64_t stamp; /* write index + 1 once event is published */
} tactus_ring_slot;

typedef struct tactus_ring {
    TACTUS_ALIGNAS(64) tactus_ring_slot slots[TACTUS_RING_CAPACITY];
    TACTUS_ALIGNAS(64) _Atomic uint64_t head; /* producer-owned write index */
    TACTUS_ALIGNAS(64) _Atomic uint64_t tail; /* consumer + overflow-drop index */
    TACTUS_ALIGNAS(64) _Atomic uint64_t dropped;
} tactus_ring;

/*
 * Backend vtable. start/stop/flush/wait run on the input thread; wake may run
 * on any thread that changes capture state or requests shutdown.
 */
typedef struct tactus_backend_ops {
    const char *name;
    uint32_t flags; /* TACTUS_CAP_* */

    /* Allocate/initialize backend state in core->backend. On failure fill err
     * and return non-zero. */
    int (*start)(tactus *core, char *err, size_t err_cap);

    /* Release backend state. Runs on the input thread after wait returns. */
    void (*stop)(tactus *core);

    /* Wake a blocked wait loop without blocking. */
    void (*wake)(tactus *core);

    /* Discard stale OS events when capture is entered. */
    void (*flush)(tactus *core);

    /* Block until an OS event, wake, or stop; submit normalized events with
     * tactus_internal_submit(). Must return promptly on wake/stop. */
    void (*wait)(tactus *core);
} tactus_backend_ops;

struct tactus {
    tactus_capabilities caps;
    char reason[TACTUS_REASON_CAPACITY];

    const tactus_backend_ops *ops;
    void *backend;
    tactus_backend resolved_backend;

    tactus_ring ring;

    /* Focus/capture state: bit 0 focused, bit 1 captured. */
    _Atomic uint32_t capture_state;
    _Atomic uint64_t release_epoch;
    _Atomic uint64_t enter_epoch;

    /* Input-thread-owned bookkeeping. */
    uint8_t held_kind[TACTUS_KEY_COUNT];
    int last_active;
    uint64_t seen_release_epoch;
    uint64_t seen_enter_epoch;

    _Atomic int stop;
    _Atomic int ready;
    _Atomic int wake_done; /* set by destroy after the final wake returns */
    int init_ok;

#ifdef _WIN32
    void *thread; /* HANDLE */
#else
    pthread_t thread;
    int thread_started;
#endif
};

/* Ring operations (single producer, single consumer). */
void tactus_ring_init(tactus_ring *ring);
void tactus_ring_push(tactus_ring *ring, const tactus_event *event);
size_t tactus_ring_drain(tactus_ring *ring, tactus_event *out, size_t capacity);
uint64_t tactus_ring_dropped(const tactus_ring *ring);

/* Normalize/submit a raw backend event on the input thread. Applies capture
 * gating and held-key tracking; timestamp_ns == 0 uses tactus_now_ns(). */
void tactus_internal_submit(
    tactus *input,
    uint64_t timestamp_ns,
    uint32_t type,
    uint32_t code,
    int32_t value,
    int32_t value_y);

/* Non-zero once tactus_destroy has requested shutdown. */
int tactus_internal_stopping(const tactus *input);

/* Clock override for deterministic C tests. Not thread-safe with live input. */
void tactus_test_clock_set(uint64_t ns);
void tactus_test_clock_clear(void);

/* Fake backend helpers for deterministic tests (requires TACTUS_BACKEND_FAKE).
 * Events with timestamp_ns == 0 are timestamped with tactus_now_ns(). */
int tactus_fake_push(tactus *input, const tactus_event *event);
/* Wait until every prior event/barrier and pending capture transition has been
 * handled by the input thread. timeout_ms == 0 waits forever. Returns 0 on
 * success, -1 on timeout or invalid input. */
int tactus_fake_barrier(tactus *input, uint32_t timeout_ms);

/* Platform backend descriptors and mapping helpers (compiled on demand). */
#ifdef TACTUS_HAS_X11
extern const tactus_backend_ops tactus_x11_ops;
unsigned tactus_x11_keysym_to_key(unsigned long keysym);
unsigned tactus_x11_button_to_key(unsigned button);
/* Fills vertical/horizontal deltas for wheel buttons 4-7 and returns 1. */
int tactus_x11_button_to_wheel(
    unsigned button, int32_t *vertical, int32_t *horizontal);
#endif

#ifdef TACTUS_HAS_WIN32
extern const tactus_backend_ops tactus_win32_ops;
unsigned tactus_win32_vkey_to_key(unsigned vkey);
unsigned tactus_win32_mouse_button_to_key(unsigned flag);
/* Map a RAWKEYBOARD vkey/scan-code/flags triple to a tactus_key. */
unsigned tactus_win32_raw_key_code(
    unsigned vkey, unsigned make_code, unsigned flags);
#endif

#ifdef TACTUS_HAS_EVDEV
extern const tactus_backend_ops tactus_evdev_ops;
unsigned tactus_evdev_keycode_to_key(unsigned keycode);
unsigned tactus_evdev_button_to_key(unsigned button);
#endif

#ifdef TACTUS_HAS_WAYLAND
extern const tactus_backend_ops tactus_wayland_ops;
unsigned tactus_wayland_keysym_to_key(uint32_t keysym);
#endif

#ifdef TACTUS_HAS_MACOS
extern const tactus_backend_ops tactus_macos_ops;
unsigned tactus_macos_hid_usage_to_key(unsigned usage);
unsigned tactus_macos_hid_button_to_key(unsigned usage);
#endif

/* Fake backend descriptor (always compiled). */
extern const tactus_backend_ops tactus_fake_ops;

#endif /* TACTUS_INTERNAL_H */
