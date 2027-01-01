/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Internal contract shared by the core, platform backends, and tests.
 * Not installed; public callers use tactus.h.
 */
#ifndef TACTUS_INTERNAL_H
#define TACTUS_INTERNAL_H

#include "tactus_common.h"

#include <stdatomic.h>

#ifndef _WIN32
#include <pthread.h>
#endif

#define TACTUS_RING_DEFAULT_CAPACITY 2048u
#define TACTUS_RING_MIN_CAPACITY 64u
#define TACTUS_RING_MAX_CAPACITY 65536u
#define TACTUS_RING_CAPACITY TACTUS_RING_DEFAULT_CAPACITY
#define TACTUS_RING_RESERVE (TACTUS_RING_DEFAULT_CAPACITY / 4u)
#define TACTUS_RING_ORDINARY_LIMIT \
    (TACTUS_RING_DEFAULT_CAPACITY - TACTUS_RING_RESERVE)
#define TACTUS_REASON_CAPACITY 256u
#define TACTUS_DIAGNOSTICS_CAPACITY 1024u
#define TACTUS_REGISTRY_MAX_ENTRIES 80u
#define TACTUS_OUTPUT_QUEUE_CAPACITY 32u
#define TACTUS_OUTPUT_REPORT_MAX 64u

#if defined(_MSC_VER)
#define TACTUS_ALIGNAS(n) __declspec(align(n))
#else
#define TACTUS_ALIGNAS(n) _Alignas(n)
#endif

/*
 * Lock-free SPSC ring with a reserve for topology, synthetic neutralization,
 * and resync events. Runtime capacity is a power of two in
 * [TACTUS_RING_MIN_CAPACITY, TACTUS_RING_MAX_CAPACITY]. The reserve is one
 * quarter of capacity; ordinary events stop at capacity minus reserve.
 */
typedef struct tactus_ring_slot {
    tact_event event;
    tact_event_time time;
    _Atomic uint64_t stamp; /* write index + 1 once event is published */
} tactus_ring_slot;

/* Producer-owned statistics kept together on their own cache line. */
typedef struct tactus_ring_stats {
    _Atomic uint64_t ordinary_dropped;
    _Atomic uint64_t critical_dropped;
    _Atomic uint64_t attempts;
    _Atomic uint64_t enqueued;
    _Atomic uint64_t high_water;
    _Atomic uint64_t last_event_ns;
    _Atomic uint64_t last_receipt_ns;
    _Atomic uint64_t last_sequence;
    _Atomic uint32_t last_source;
    _Atomic uint32_t last_resolution_ns;
    _Atomic uint64_t source_counts[TACT_TIMESTAMP_HARDWARE + 1];
} tactus_ring_stats;

typedef struct tactus_ring {
    tactus_ring_slot *slots;
    tact_alloc_fn alloc;
    tact_free_fn free;
    void *alloc_user;
    size_t capacity;
    size_t mask;
    size_t reserve;
    size_t ordinary_limit;
    TACTUS_ALIGNAS(64) _Atomic uint64_t head; /* producer-owned write index */
    TACTUS_ALIGNAS(64) _Atomic uint64_t tail; /* consumer-owned read index */
    TACTUS_ALIGNAS(64) tactus_ring_stats stats;
} tactus_ring;

typedef struct tactus_output_command {
    int kind;
    uint32_t device_id;
    uint32_t output_id;
    int32_t value;
    int32_t low;
    int32_t high;
    uint32_t duration_ms;
    uint32_t data_size;
    uint8_t data[TACTUS_OUTPUT_REPORT_MAX];
} tactus_output_command;

/*
 * Compiled-in and registered backend descriptor table. Core selection only
 * iterates these descriptors; backend names/selectors live here, not in core
 * switches. Entries are immutable after registration and remain valid for the
 * process lifetime so active handles survive unregister.
 */
typedef struct tactus_registry_entry {
    const char *name;
    tact_backend selector;
    int auto_priority;
    const tact_backend_ops *ops;
    int builtin;
    _Atomic int active;
} tactus_registry_entry;

const tactus_registry_entry *tactus_registry_find_selector(tact_backend);
const tactus_registry_entry *tactus_registry_find_name(const char *name);
int tactus_registry_selector_known(tact_backend);
const char *tactus_registry_selector_name(tact_backend);
size_t tactus_registry_collect_auto(
    const tactus_registry_entry **out, size_t capacity);
uint32_t tactus_registry_compiled_features(void);
int tactus_registry_register(
    const tact_backend_desc *desc, char *error, size_t error_cap);
int tactus_registry_unregister(const char *name);

struct tact {
    tact_capabilities caps;
    char reason[TACTUS_REASON_CAPACITY];
    tact_hooks hooks;
    void *alloc_base;
    int caller_driven;

    const tact_backend_ops *ops;
    void *backend_state;
    tact_host host;
    tact_backend resolved_backend;
    tact_backend requested_backend;

    /* Candidate chain for AUTO/preferred/explicit backend selection. */
    const tactus_registry_entry **candidate_entries;
    size_t candidate_count;
    size_t candidate_index;
    uint32_t fallback_attempts;
    uint32_t compiled_features;
    _Atomic uint64_t output_attempts;
    _Atomic uint64_t output_failures;
    _Atomic int32_t last_output_error;
    void *diag_lock;
    char diagnostics[TACTUS_DIAGNOSTICS_CAPACITY];
    char caps_diagnostics[TACTUS_DIAGNOSTICS_CAPACITY];

    /* Backend timestamp hint, set during start or by core defaults. */
    _Atomic uint32_t timestamp_source;
    _Atomic uint32_t timestamp_resolution_ns;

    tactus_ring ring;

    /* Device registry; protected by device_lock. */
    void *device_lock;
    tactus_device_token **devices;
    size_t device_count;
    size_t device_capacity;
    uint32_t next_device_id;

    /* Focus/capture state: bit 0 focused, bit 1 captured. */
    _Atomic uint32_t capture_state;
    _Atomic uint64_t release_epoch;
    _Atomic uint64_t enter_epoch;

    /* Allocation-free output command queue; protected by command_lock. */
    void *command_lock;
    tactus_output_command commands[TACTUS_OUTPUT_QUEUE_CAPACITY];
    size_t command_head;
    size_t command_tail;
    size_t command_count;

    /* Readiness/teardown handshake; protected by life_sync. */
    void *life_sync;

    /* Input-thread-owned bookkeeping. */
    int last_active;
    uint64_t seen_release_epoch;
    uint64_t seen_enter_epoch;

    _Atomic int stop;
    _Atomic int ready;
    _Atomic int wake_done; /* set by destroy after the final wake returns */
    _Atomic int started;
    int init_ok;

#ifdef _WIN32
    void *thread; /* HANDLE */
#else
    pthread_t thread;
    int thread_started;
#endif
};

/* Ring operations (single producer, single consumer). Push returns 1 when the
 * event was queued and 0 when dropped. */
int tactus_ring_init(tactus_ring *ring, uint32_t capacity);
int tactus_ring_init_alloc(
    tactus_ring *ring, uint32_t capacity,
    tact_alloc_fn alloc, tact_free_fn free, void *alloc_user);
void tactus_ring_destroy(tactus_ring *ring);
int tactus_ring_push(tactus_ring *ring, const tact_event *event);
int tactus_ring_push_critical(tactus_ring *ring, const tact_event *event);
int tactus_ring_push_timed(
    tactus_ring *ring, const tact_event *event,
    const tact_event_time *time, int critical);
size_t tactus_ring_drain(tactus_ring *ring, tact_event *out, size_t capacity);
size_t tactus_ring_drain_timed(
    tactus_ring *ring, tact_event *out, tact_event_time *time,
    size_t capacity);
uint64_t tactus_ring_dropped(const tactus_ring *ring);
void tactus_ring_get_stats(const tactus_ring *ring, tact_statistics *out);

/*
 * Core registration and input submission (input thread, or test setup before
 * start). Registration allocates a stable token and queues DEVICE_ADDED after
 * the device is visible to snapshots. Deferred registration makes the device
 * visible without publishing topology yet; startup paths publish ADDED once
 * initialization succeeds or discard it silently on failure. Unregistration
 * queues optional synthetic neutralization followed by DEVICE_REMOVED after
 * removing the snapshot entry.
 * submit_frame with timestamp_ns == 0 uses the host clock and frame == 0
 * assigns the next per-device sequence number.
 */
tactus_device_token *tactus_core_register_device(
    tact *core, const tactus_device_desc *desc);
tactus_device_token *tactus_core_register_device_deferred(
    tact *core, const tactus_device_desc *desc);
void tactus_core_publish_device_added(
    tact *core, tactus_device_token *device);
int tactus_core_discard_device(tact *core, tactus_device_token *device);
int tactus_core_unregister_device(tact *core, tactus_device_token *device);
void tactus_core_submit_contact(
    tact *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tact_contact_event *contact);
void tactus_core_submit_gesture(
    tact *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tact_gesture_event *gesture);
void tactus_core_submit_text(
    tact *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    uint32_t codepoint);
void tactus_core_submit_frame(
    tact *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_frame_entry *entries,
    size_t count);
void tactus_core_submit_contact_timed(
    tact *core, tactus_device_token *device,
    const tactus_submit_time *time, uint32_t frame,
    const tact_contact_event *contact);
void tactus_core_submit_gesture_timed(
    tact *core, tactus_device_token *device,
    const tactus_submit_time *time, uint32_t frame,
    const tact_gesture_event *gesture);
void tactus_core_submit_text_timed(
    tact *core, tactus_device_token *device,
    const tactus_submit_time *time, uint32_t frame,
    uint32_t codepoint);
void tactus_core_submit_frame_timed(
    tact *core, tactus_device_token *device,
    const tactus_submit_time *time, uint32_t frame,
    const tactus_frame_entry *entries, size_t count);
void tactus_core_set_timestamp_hint(
    tact *core, uint32_t source, uint32_t resolution_ns);
void tactus_core_append_diagnostic(tact *core, const char *line);
uint32_t tactus_core_device_id(const tactus_device_token *device);

/* Non-zero once tact_close has requested shutdown. */
int tactus_internal_stopping(const tact *input);

/* Shared timestamp, HID, and axis helpers live in tactus_common.h. */

/* Return the active backend state when ops matches, else NULL. */
void *tactus_core_backend_state(const tact *core, const tact_backend_ops *ops);
int tactus_core_is_caller_driven(const tact *core);
int tactus_core_service(tact *core, int timeout_ms);

#ifdef TACTUS_ENABLE_TEST_HOOKS
/* Clock override for deterministic C tests. Not thread-safe with live input. */
void tactus_test_clock_set(uint64_t ns);
void tactus_test_clock_clear(void);
/* Deterministically fail a backend's start() once or until cleared. */
void tactus_test_fail_backend_start(tact_backend backend);
void tactus_test_clear_backend_failures(void);
#endif

/* Platform backend descriptors and mapping helpers (compiled on demand). */
#ifdef TACTUS_HAS_X11
extern const tact_backend_ops tactus_x11_ops;
tact_control_role tactus_x11_keycode_to_role(unsigned keycode);
tact_control_role tactus_x11_button_to_role(unsigned button);
/* Fills vertical/horizontal wheel deltas for buttons 4-7 and returns 1. */
int tactus_x11_button_to_wheel(
    unsigned button, int32_t *vertical, int32_t *horizontal);
#endif

#ifdef TACTUS_HAS_WIN32
extern const tact_backend_ops tactus_win32_ops;
tact_control_role tactus_win32_raw_key_role(
    unsigned vkey, unsigned make_code, unsigned flags);
tact_control_role tactus_win32_mouse_button_to_role(unsigned flag);
#endif

#ifdef TACTUS_HAS_EVDEV
extern const tact_backend_ops tactus_evdev_ops;
tact_control_role tactus_evdev_keycode_to_role(unsigned keycode);
tact_control_role tactus_evdev_button_to_role(unsigned button);
tact_control_role tactus_evdev_gamepad_button_to_role(unsigned button);
int tactus_evdev_timestamp_from_input_event(
    int64_t tv_sec, int64_t tv_usec, uint64_t *out_ns);
uint32_t tactus_evdev_keycode_to_hid_usage(unsigned keycode);
uint32_t tactus_evdev_media_keycode_to_hid_usage(unsigned keycode);
#endif

#ifdef TACTUS_HAS_WAYLAND
extern const tact_backend_ops tactus_wayland_ops;
tact_control_role tactus_wayland_keycode_to_role(unsigned keycode);
#endif

#ifdef TACTUS_HAS_MACOS
extern const tact_backend_ops tactus_macos_ops;
tact_control_role tactus_macos_hid_usage_to_role(uint32_t usage);
tact_control_role tactus_macos_hid_button_to_role(unsigned usage);
#endif

/* Optional test backend descriptor (tests/development builds). */
#ifdef TACTUS_ENABLE_TEST_BACKEND
extern const tact_backend_ops tactus_test_ops;
#endif

#endif /* TACTUS_INTERNAL_H */
