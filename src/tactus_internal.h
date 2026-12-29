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

#define TACTUS_RING_CAPACITY 2048u
#define TACTUS_RING_RESERVE 512u
#define TACTUS_RING_ORDINARY_LIMIT (TACTUS_RING_CAPACITY - TACTUS_RING_RESERVE)
#define TACTUS_RING_MASK (TACTUS_RING_CAPACITY - 1u)
#define TACTUS_REASON_CAPACITY 256u
#define TACTUS_REGISTRY_MAX_ENTRIES 80u

#if defined(_MSC_VER)
#define TACTUS_ALIGNAS(n) __declspec(align(n))
#else
#define TACTUS_ALIGNAS(n) _Alignas(n)
#endif

/*
 * Lock-free SPSC ring with a reserve for topology, synthetic neutralization,
 * and resync events.
 *
 * Ordinary control/axis events are rejected (drop incoming, count in dropped)
 * once ordinary occupancy reaches TACTUS_RING_ORDINARY_LIMIT. Critical events
 * may use the remaining reserve slots. The producer never overwrites queued
 * events, so a burst of input cannot displace device topology or synthetic
 * releases. Capacity is a power of two.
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
    TACTUS_ALIGNAS(64) tactus_ring_slot slots[TACTUS_RING_CAPACITY];
    TACTUS_ALIGNAS(64) _Atomic uint64_t head; /* producer-owned write index */
    TACTUS_ALIGNAS(64) _Atomic uint64_t tail; /* consumer-owned read index */
    TACTUS_ALIGNAS(64) tactus_ring_stats stats;
} tactus_ring;

/*
 * Backend vtable. start/stop/flush/sync_state/wait run on the input thread;
 * wake may run on any thread that changes capture state or requests shutdown.
 *
 * Backends own device discovery and native-code-to-control-id maps. They
 * normalize absolute axes to TACT_AXIS_FULL_SCALE and submit frames through
 * tactus_core_submit_frame(). Capture gating, state tracking, neutralization,
 * and ring enqueueing stay in the core.
 */
typedef struct tactus_backend_ops {
    const char *name;
    uint32_t flags; /* TACT_FEATURE_* / TACT_CAP_* */
    uint32_t default_timestamp_source;
    uint32_t default_timestamp_resolution_ns;

    /* Allocate/initialize backend state in core->backend. On failure fill err
     * and return non-zero. */
    int (*start)(tact *core, char *err, size_t err_cap);

    /* Release backend state. Runs on the input thread after wait returns. */
    void (*stop)(tact *core);

    /* Wake a blocked wait loop without blocking. */
    void (*wake)(tact *core);

    /* Discard queued stale reports when capture is entered. */
    void (*flush)(tact *core);

    /* Optional state query. Called on capture entry after flush; submits known
     * current control values as frames whose entries carry RESYNC (the core
     * adds SYNTHETIC), or NULL when the backend cannot query state. */
    void (*sync_state)(tact *core);

    /* Block until an OS event, wake, or stop; must return promptly on
     * wake/stop. */
    void (*wait)(tact *core);

    /* Device output operations run on the input thread. They return 0 on
     * success and -1 when unsupported, unknown, or rejected. Implementations
     * are optional; omit or return -1 when the backend cannot send output. */
    int (*output_scalar)(
        tact *core, uint32_t device_id, uint32_t output_id, int32_t value);
    int (*rumble)(
        tact *core, uint32_t device_id,
        int32_t low, int32_t high, uint32_t duration_ms);
    int (*output_report)(
        tact *core, uint32_t device_id, uint32_t output_id,
        const uint8_t *data, size_t size);
} tactus_backend_ops;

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
    uint32_t flags;
    const tactus_backend_ops *impl_ops;
    const tact_backend_ops *public_ops;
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

    const tactus_backend_ops *ops;
    void *backend;
    tact_backend resolved_backend;
    tact_backend requested_backend;

    /* Candidate chain for AUTO/preferred/explicit backend selection. */
    const tactus_registry_entry **candidate_entries;
    size_t candidate_count;
    size_t candidate_index;
    const tactus_registry_entry *current_entry;
    const tact_backend_ops *public_ops;
    tactus_backend_ops ops_storage; /* owned adapter vtable for public backend */
    uint32_t fallback_attempts;
    uint32_t compiled_features;
    _Atomic uint64_t output_attempts;
    _Atomic uint64_t output_failures;
    _Atomic int32_t last_output_error;
    char diagnostics[1024];
    char diagnostic_line[TACTUS_REASON_CAPACITY];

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

    /* Output command queue; protected by command_lock. */
    void *command_lock;
    struct tactus_output_command *command_head;
    struct tactus_output_command *command_tail;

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
void tactus_ring_init(tactus_ring *ring);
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
 * Core registration and input submission (input thread, or fake setup before
 * start). Registration allocates a stable token and queues DEVICE_ADDED after
 * the device is visible to snapshots. Deferred registration makes the device
 * visible without publishing topology yet; startup paths publish ADDED once
 * initialization succeeds or discard it silently on failure. Unregistration
 * queues optional synthetic neutralization followed by DEVICE_REMOVED after
 * removing the snapshot entry.
 * submit_frame with timestamp_ns == 0 uses tact_now_ns() and frame == 0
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

/* Non-zero once tact_destroy has requested shutdown. */
int tactus_internal_stopping(const tact *input);

/* Shared timestamp, HID, and axis helpers live in tactus_common.h. */

/* Public backend adapter (tactus_backend_adapter.c). */
void *tactus_public_adapter_state(const tact *core);
void tactus_public_adapter_fill(
    tact *core, const tactus_registry_entry *entry,
    tactus_backend_ops *storage);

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
extern const tactus_backend_ops tactus_win32_ops;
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
extern const tactus_backend_ops tactus_macos_ops;
tact_control_role tactus_macos_hid_usage_to_role(uint32_t usage);
tact_control_role tactus_macos_hid_button_to_role(unsigned usage);
#endif

/* Fake backend descriptor (always compiled). */
extern const tact_backend_ops tactus_fake_ops;

#endif /* TACTUS_INTERNAL_H */
