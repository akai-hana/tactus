/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus public backend contract.
 *
 * This optional header defines the out-of-tree backend ABI. A backend is a
 * small platform adapter that discovers devices, submits normalized controls,
 * and performs device output requests. It never accesses core internals and
 * never includes tactus_internal.h. All state changes go through the
 * tact_host callbacks provided to start().
 *
 * Ownership and lifetime:
 *   - A backend descriptor and its name are copied by tact_register_backend.
 *   - The tact_backend_ops callback table and every string it references must
 *     remain valid until the backend is unregistered and all handles created
 *     with it are destroyed.
 *   - Descriptors and submission arrays passed to host callbacks are copied
 *     synchronously; they may be stack allocated and need not outlive the call.
 *   - A device token returned by register_device stays valid until the backend
 *     calls unregister_device() or discard_device() for that token.
 *   - start() runs on the owner thread during tact_open(): the core input
 *     thread for default handles, or the caller thread for caller-driven
 *     handles. On failure it must release any partial allocations and return
 *     non-zero with a human-readable message in error. stop() is called
 *     exactly once after a successful start(); it runs during tact_close().
 *   - stop, flush, sync_state, wait, and output callbacks run on the owner
 *     thread: the core input thread for default handles, or the caller thread
 *     during tact_open()/tact_wait_event()/tact_close() for caller-driven
 *     handles. Wait/timeout callbacks may run from tact_wait_event() after
 *     tact_open(); wake may run on any thread that changes capture state or
 *     asks the process to stop.
 *   - wait must return when input, wake, or stop is pending, or promptly once
 *     timeout_ms elapsed. timeout_ms < 0 waits indefinitely; 0 polls without
 *     blocking; a positive value bounds the wait in milliseconds. Spurious
 *     returns are allowed; callers re-check stopping/wake.
 *   - Output callbacks return 0 on success and non-zero on failure. They run
 *     asynchronously; tact_statistics_get() counts accepted commands, backend
 *     failures, and records the last failure status.
 */
#ifndef TACTUS_BACKEND_H
#define TACTUS_BACKEND_H

#include "tactus.h"

#include <stdint.h>

/* Backend ABI version checked at registration and in tact_host.abi_version. */
#define TACT_BACKEND_ABI_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Opaque core-owned device handle. Backends only pass it back to host
 * callbacks; it cannot be dereferenced or freed by a backend.
 */
typedef struct tactus_device_token tactus_device_token;

/*
 * Normalized control descriptor copied by the core when a device is
 * registered. Flags are static control flags (for example
 * TACT_CONTROL_FLAG_BIPOLAR). Strings may be NULL or stack allocated.
 * initial_value/initial_valid describe the current state at registration.
 */
typedef struct tact_control_desc {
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
    int32_t initial_value;
    int initial_valid;
    const char *name;
    const char *unit;
} tact_control_desc;

/* Writable device output descriptor copied at registration. */
typedef struct tact_output_desc {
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
} tact_output_desc;

/*
 * Device description copied synchronously at registration. controls and
 * outputs are arrays of control_count/output_count entries. max_contacts
 * bounds simultaneous contacts; zero means none.
 */
typedef struct tact_device_desc {
    uint32_t class_flags;
    uint32_t vendor_id;
    uint32_t product_id;
    uint32_t bus;
    const char *name;
    const tact_control_desc *controls;
    uint32_t control_count;
    uint32_t max_contacts;
    const tact_output_desc *outputs;
    uint32_t output_count;
} tact_device_desc;

/*
 * One scalar control update. control_id is the dense 1-based id assigned in
 * registration order. flags carries TACT_EVENT_FLAG_RESYNC for state-query
 * entries; live input uses 0. The core adds SYNTHETIC to resync entries.
 */
typedef struct tact_frame_entry {
    uint32_t control_id;
    int32_t value;
    uint32_t flags;
} tact_frame_entry;

/*
 * Timestamp provenance supplied with a submission. event_ns/receipt_ns of
 * zero use the host now_ns() clock for the missing value (the configured core
 * clock hook, or tact_now_ns() by default). RECEIPT forces
 * event_ns == receipt_ns. resolution_ns == 0 means unknown.
 */
typedef struct tact_submit_time {
    uint64_t event_ns;
    uint64_t receipt_ns;
    uint32_t source;        /* tact_timestamp_source */
    uint32_t resolution_ns;
} tact_submit_time;

/*
 * Core-owned callback table passed to start(). The table and user_data remain
 * valid until stop() returns. user_data is reserved for the core. Callbacks
 * invoked by the backend run on the owner thread: the input thread for default
 * handles, or the caller thread during start() and later caller-driven
 * tact_wait_event() calls. wake, now_ns, stopping, and append_diagnostic are
 * safe from any thread. Diagnostics appended before start() returns are
 * included in tact_capabilities_get().diagnostics.
 *
 * register_device publishes DEVICE_ADDED immediately. register_device_deferred
 * makes the device visible without topology event; call publish_device_added
 * when startup succeeds or discard_device to remove silently. unregister_
 * device emits synthetic neutralization while active, removes the snapshot,
 * then queues DEVICE_REMOVED.
 *
 * now_ns returns the handle clock: config.hooks->clock_ns when configured,
 * otherwise tact_now_ns(); safe from any thread. submit_frame groups scalar
 * updates under one frame number and timestamp.
 * submit_contact/gesture/text submit typed events. frame == 0 assigns the next
 * per-device frame number. These calls apply capture gating and core
 * normalization; backends still normalize absolute axes to
 * TACT_AXIS_FULL_SCALE (see tact_normalize_axis). set_timestamp_hint records
 * the backend's default source/resolution for tact_capabilities_get.
 */
typedef struct tact_host {
    uint32_t abi_version;   /* TACT_BACKEND_ABI_VERSION */
    void *user_data;        /* core-owned; do not inspect or replace */

    uint64_t (*now_ns)(void *user_data);
    int (*stopping)(void *user_data);
    uint32_t (*device_id)(const tactus_device_token *device);

    tactus_device_token *(*register_device)(
        void *user_data, const tact_device_desc *desc);
    tactus_device_token *(*register_device_deferred)(
        void *user_data, const tact_device_desc *desc);
    void (*publish_device_added)(
        void *user_data, tactus_device_token *device);
    int (*discard_device)(
        void *user_data, tactus_device_token *device);
    int (*unregister_device)(
        void *user_data, tactus_device_token *device);

    void (*submit_frame)(
        void *user_data, tactus_device_token *device,
        const tact_submit_time *time, uint32_t frame,
        const tact_frame_entry *entries, size_t count);
    void (*submit_contact)(
        void *user_data, tactus_device_token *device,
        const tact_submit_time *time, uint32_t frame,
        const tact_contact_event *contact);
    void (*submit_gesture)(
        void *user_data, tactus_device_token *device,
        const tact_submit_time *time, uint32_t frame,
        const tact_gesture_event *gesture);
    void (*submit_text)(
        void *user_data, tactus_device_token *device,
        const tact_submit_time *time, uint32_t frame,
        uint32_t codepoint);

    void (*set_timestamp_hint)(
        void *user_data, uint32_t source, uint32_t resolution_ns);
    void (*append_diagnostic)(void *user_data, const char *line);
} tact_host;

/*
 * Backend operations table. Required callbacks: start, stop, wake, wait.
 * Omit (NULL) optional callbacks the backend cannot perform; the core reports
 * the corresponding capability as unavailable and rejects unsupported output.
 *
 * flags is a bitmask of TACT_FEATURE_*
 * advertised by this backend. It must only contain features the backend
 * actually implements at runtime. start may refine runtime capabilities only
 * through failure; capabilities are fixed after start succeeds.
 */
typedef struct tact_backend_ops {
    uint32_t abi_version;   /* TACT_BACKEND_ABI_VERSION */
    const char *name;       /* optional diagnostic name; descriptor name wins */
    uint32_t flags;         /* TACT_FEATURE_* capabilities */

    int (*start)(
        const tact_host *host, void **state, char *error, size_t error_cap);
    void (*stop)(void *state);
    void (*wake)(void *state);
    void (*flush)(void *state);
    void (*sync_state)(void *state);
    /* Wait for input/wake/stop. timeout_ms < 0 waits indefinitely, 0 polls
     * without blocking, positive bounds the wait. Required. */
    void (*wait)(void *state, int timeout_ms);

    int (*output_scalar)(
        void *state, uint32_t device_id, uint32_t output_id, int32_t value);
    int (*rumble)(
        void *state, uint32_t device_id,
        int32_t low, int32_t high, uint32_t duration_ms);
    int (*output_report)(
        void *state, uint32_t device_id, uint32_t output_id,
        const uint8_t *data, size_t size);
} tact_backend_ops;

/*
 * Registration descriptor. name must be a non-empty unique backend name.
 * auto_priority > 0 includes the backend in TACT_BACKEND_AUTO in descending
 * priority order after built-in platform priorities; 0 limits it to explicit
 * tact_open() with a custom configuration selection. ops must remain valid until
 * unregister + destroy of all handles. flags/name copied by registration.
 */
typedef struct tact_backend_desc {
    const char *name;
    int auto_priority;
    const tact_backend_ops *ops;
} tact_backend_desc;

/*
 * Fixed-point linear normalization used by backends. Maps raw in
 * [logical_min, logical_max] to [target_min, target_max], saturating outside
 * logical bounds and rounding nearest (ties toward +infinity). Returns 0 for
 * invalid ranges or NULL out without writing out, 1 on success.
 */
static inline int tact_normalize_axis(
    int64_t raw,
    int32_t logical_min,
    int32_t logical_max,
    int32_t target_min,
    int32_t target_max,
    int32_t *out) {
    if (!out || logical_max <= logical_min || target_max <= target_min) {
        return 0;
    }
    if (raw < (int64_t)logical_min) raw = logical_min;
    if (raw > (int64_t)logical_max) raw = logical_max;
    const uint64_t delta = (uint64_t)(raw - (int64_t)logical_min);
    const uint64_t logical_span =
        (uint64_t)((int64_t)logical_max - (int64_t)logical_min);
    const uint64_t target_span =
        (uint64_t)((int64_t)target_max - (int64_t)target_min);
    const uint64_t scaled = delta * target_span;
    uint64_t quotient = scaled / logical_span;
    const uint64_t remainder = scaled % logical_span;
    if (remainder * 2u >= logical_span) quotient++;
    *out = (int32_t)((int64_t)target_min + (int64_t)quotient);
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* TACTUS_BACKEND_H */
