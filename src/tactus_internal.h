/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Internal contract shared by the tactus core, platform backends, and tests.
 * Not part of the public API; do not install this header.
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

/* Fixed-capacity lock-free SPSC ring with drop-oldest overflow policy. */
typedef struct tactus_ring_slot {
    tactus_event event;
    _Atomic uint64_t stamp; /* write index + 1 once event is published */
} tactus_ring_slot;

typedef struct tactus_ring {
    tactus_ring_slot slots[TACTUS_RING_CAPACITY];
    _Atomic uint64_t head; /* producer-owned write index */
    _Atomic uint64_t tail; /* advanced by consumer reads and producer drops */
    _Atomic uint64_t dropped;
} tactus_ring;

/* Backend vtable. All callbacks except wake run on the input thread. */
typedef struct tactus_backend_ops {
    const char *name;
    uint32_t flags; /* TACTUS_CAP_* */

    /* Allocate/initialize backend state; store it in core->backend.
     * Return 0 on success, non-zero on failure with a message in err. */
    int (*start)(tactus *core, char *err, size_t err_cap);

    /* Release backend state (called on input thread after the wait loop). */
    void (*stop)(tactus *core);

    /* Wake a blocked wait loop. Safe from the capture-setting thread. */
    void (*wake)(tactus *core);

    /* Discard pending stale OS events when capture is entered. */
    void (*flush)(tactus *core);

    /* Block until a raw event, wake, or stop; submit normalized events via
     * tactus_internal_submit(). Must return on wake/stop without blocking. */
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
    int init_ok;
    char init_error[TACTUS_REASON_CAPACITY];

#ifdef _WIN32
    void *thread; /* HANDLE */
#else
    pthread_t thread;
    int thread_started;
#endif
};

/* Ring operations (single producer, single consumer). */
void tactus_ring_push(tactus_ring *ring, const tactus_event *event);
size_t tactus_ring_drain(tactus_ring *ring, tactus_event *out, size_t capacity);
uint64_t tactus_ring_dropped(const tactus_ring *ring);

/*
 * Normalize/submit a raw backend event on the input thread. Applies capture
 * gating and held-key tracking. timestamp_ns == 0 uses tactus_now_ns().
 */
void tactus_internal_submit(
    tactus *input,
    uint64_t timestamp_ns,
    uint32_t type,
    uint32_t code,
    int32_t value,
    int32_t value_y
);

/* True once tactus_destroy has requested shutdown (for backend wait loops). */
int tactus_internal_stopping(const tactus *input);

/* Clock override for deterministic C tests. Not thread-safe with live input. */
void tactus_test_clock_set(uint64_t ns);
void tactus_test_clock_clear(void);

/* Fake backend helpers for deterministic tests (requires TACTUS_BACKEND_FAKE).
 * An event with timestamp_ns == 0 is timestamped with tactus_now_ns(). */
int tactus_fake_push(tactus *input, const tactus_event *event);
/* Wait until every event/barrier enqueued before this call has been handled
 * by the input thread (including pending capture/focus transitions). Returns 0
 * on success, -1 on timeout/invalid input. timeout_ms == 0 waits forever. */
int tactus_fake_barrier(tactus *input, uint32_t timeout_ms);

/* Platform backend descriptors, compiled only when their source is built. */
#ifdef TACTUS_HAS_X11
extern const tactus_backend_ops tactus_x11_ops;
unsigned tactus_x11_keysym_to_key(unsigned long keysym);
unsigned tactus_x11_button_to_key(unsigned button);
/* Returns non-zero and fills vertical/horizontal deltas for wheel buttons 4-7. */
int tactus_x11_button_to_wheel(
    unsigned button, int32_t *vertical, int32_t *horizontal);
#endif

#ifdef TACTUS_HAS_WIN32
extern const tactus_backend_ops tactus_win32_ops;
unsigned tactus_win32_vkey_to_key(unsigned vkey);
unsigned tactus_win32_mouse_button_to_key(unsigned flag);
/* Maps a RAWKEYBOARD vkey/scan code/flags triple to a tactus_key. */
unsigned tactus_win32_raw_key_code(
    unsigned vkey, unsigned make_code, unsigned flags);
#endif

/* Fake backend descriptor (always compiled). */
extern const tactus_backend_ops tactus_fake_ops;

#endif /* TACTUS_INTERNAL_H */
