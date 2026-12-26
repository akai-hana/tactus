/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Internal contract shared by the core, platform backends, and tests.
 * Not installed; public callers use tactus.h.
 */
#ifndef TACTUS_INTERNAL_H
#define TACTUS_INTERNAL_H

#include "tactus.h"

#include <limits.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#ifndef _WIN32
#include <pthread.h>
#endif

#define TACTUS_RING_CAPACITY 2048u
#define TACTUS_RING_RESERVE 512u
#define TACTUS_RING_ORDINARY_LIMIT (TACTUS_RING_CAPACITY - TACTUS_RING_RESERVE)
#define TACTUS_RING_MASK (TACTUS_RING_CAPACITY - 1u)
#define TACTUS_REASON_CAPACITY 256u
#define TACTUS_MAX_CONTACTS 64u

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
    tactus_event event;
    _Atomic uint64_t stamp; /* write index + 1 once event is published */
} tactus_ring_slot;

typedef struct tactus_ring {
    TACTUS_ALIGNAS(64) tactus_ring_slot slots[TACTUS_RING_CAPACITY];
    TACTUS_ALIGNAS(64) _Atomic uint64_t head; /* producer-owned write index */
    TACTUS_ALIGNAS(64) _Atomic uint64_t tail; /* consumer-owned read index */
    TACTUS_ALIGNAS(64) _Atomic uint64_t dropped;
} tactus_ring;

/*
 * Normalized backend device description. The core copies all strings, the
 * control array, and output descriptors at registration; descriptors may be
 * stack-allocated.
 */
typedef struct tactus_control_desc {
    tactus_control_kind kind;
    uint32_t flags; /* static flags such as TACTUS_CONTROL_FLAG_BIPOLAR */
    tactus_control_role role;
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
} tactus_control_desc;

typedef struct tactus_output_desc {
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
} tactus_output_desc;

typedef struct tactus_device_desc {
    uint32_t class_flags;
    uint32_t vendor_id;
    uint32_t product_id;
    uint32_t bus;
    const char *name;
    const tactus_control_desc *controls;
    uint32_t control_count;
    uint32_t max_contacts;
    const tactus_output_desc *outputs;
    uint32_t output_count;
} tactus_device_desc;

/* One scalar update. control_id is the dense 1-based id inside the device. */
typedef struct tactus_frame_entry {
    uint32_t control_id;
    int32_t value;
    uint32_t flags; /* TACTUS_EVENT_FLAG_*; 0 for live OS input */
} tactus_frame_entry;

typedef struct tactus_device_token tactus_device_token;

/*
 * Backend vtable. start/stop/flush/sync_state/wait run on the input thread;
 * wake may run on any thread that changes capture state or requests shutdown.
 *
 * Backends own device discovery and native-code-to-control-id maps. They
 * normalize absolute axes to TACTUS_AXIS_FULL_SCALE and submit frames through
 * tactus_core_submit_frame(). Capture gating, state tracking, neutralization,
 * and ring enqueueing stay in the core.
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

    /* Discard queued stale reports when capture is entered. */
    void (*flush)(tactus *core);

    /* Optional state query. Called on capture entry after flush; submits known
     * current control values as frames whose entries carry RESYNC (the core
     * adds SYNTHETIC), or NULL when the backend cannot query state. */
    void (*sync_state)(tactus *core);

    /* Block until an OS event, wake, or stop; must return promptly on
     * wake/stop. */
    void (*wait)(tactus *core);

    /* Device output operations run on the input thread. They return 0 on
     * success and -1 when unsupported, unknown, or rejected. Implementations
     * are optional; omit or return -1 when the backend cannot send output. */
    int (*output_scalar)(
        tactus *core, uint32_t device_id, uint32_t output_id, int32_t value);
    int (*rumble)(
        tactus *core, uint32_t device_id,
        int32_t low, int32_t high, uint32_t duration_ms);
    int (*output_report)(
        tactus *core, uint32_t device_id, uint32_t output_id,
        const uint8_t *data, size_t size);
} tactus_backend_ops;

struct tactus {
    tactus_capabilities caps;
    char reason[TACTUS_REASON_CAPACITY];

    const tactus_backend_ops *ops;
    void *backend;
    tactus_backend resolved_backend;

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
int tactus_ring_push(tactus_ring *ring, const tactus_event *event);
int tactus_ring_push_critical(tactus_ring *ring, const tactus_event *event);
size_t tactus_ring_drain(tactus_ring *ring, tactus_event *out, size_t capacity);
uint64_t tactus_ring_dropped(const tactus_ring *ring);

/* Core registration and input submission (input thread, or fake setup before
 * start). Registration allocates a stable token and queues DEVICE_ADDED after
 * the device is visible to snapshots. Deferred registration makes the device
 * visible without publishing topology yet; startup paths publish ADDED once
 * initialization succeeds or discard it silently on failure. Unregistration
 * queues optional synthetic neutralization followed by DEVICE_REMOVED after
 * removing the snapshot entry.
 * submit_frame with timestamp_ns == 0 uses tactus_now_ns() and frame == 0
 * assigns the next per-device sequence number. */
tactus_device_token *tactus_core_register_device(
    tactus *core, const tactus_device_desc *desc);
tactus_device_token *tactus_core_register_device_deferred(
    tactus *core, const tactus_device_desc *desc);
void tactus_core_publish_device_added(
    tactus *core, tactus_device_token *device);
int tactus_core_discard_device(tactus *core, tactus_device_token *device);
int tactus_core_unregister_device(tactus *core, tactus_device_token *device);
void tactus_core_submit_contact(
    tactus *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_contact_event *contact);
void tactus_core_submit_gesture(
    tactus *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_gesture_event *gesture);
void tactus_core_submit_text(
    tactus *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    uint32_t codepoint);
void tactus_core_submit_frame(
    tactus *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_frame_entry *entries,
    size_t count);
uint32_t tactus_core_device_id(const tactus_device_token *device);

/* Non-zero once tactus_destroy has requested shutdown. */
int tactus_internal_stopping(const tactus *input);

/*
 * Integer fixed-point axis normalization. Maps raw in [logical_min,
 * logical_max] linearly to [target_min, target_max] with saturation and
 * nearest-integer rounding (ties round toward +infinity). Returns 0 for
 * invalid ranges (logical_max <= logical_min or target_max <= target_min)
 * without writing out; returns 1 on success. Tactus axis target spans are at
 * most 2^31, keeping the intermediate 64-bit product in range for int32
 * logical bounds.
 */
static inline int tactus_normalize_axis(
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
    /* Both spans and delta are <= 2^32 - 1, so their unsigned product fits
     * exactly in uint64_t even for full int32 logical and target bounds. */
    const uint64_t scaled = delta * target_span;
    uint64_t quotient = scaled / logical_span;
    const uint64_t remainder = scaled % logical_span;
    if (remainder * 2u >= logical_span) quotient++;
    const int64_t result = (int64_t)target_min + (int64_t)quotient;
    *out = (int32_t)result;
    return 1;
}

/*
 * Portable HID field helpers used by the Windows HID report path and fuzz
 * tests. A HID report is a little-endian bit-packed byte stream. Extract at
 * most 32 bits starting at an arbitrary bit offset; reject NULL/out-of-range
 * offsets, zero/oversized widths, and arithmetic overflow. On success the
 * unchecked unsigned field value is stored in *out.
 */
static inline int tactus_hid_extract_bits(
    const uint8_t *report,
    size_t report_size,
    size_t bit_offset,
    unsigned bit_size,
    uint32_t *out) {
    if (!report || !out || bit_size == 0 || bit_size > 32 ||
        report_size > SIZE_MAX / 8u) {
        return 0;
    }
    if (bit_offset > SIZE_MAX - bit_size) return 0;
    if (bit_offset + bit_size > report_size * 8u) return 0;
    uint32_t value = 0;
    for (unsigned i = 0; i < bit_size; ++i) {
        const size_t bit = bit_offset + i;
        const uint8_t byte = report[bit / 8u];
        value |= (uint32_t)((byte >> (bit % 8u)) & 1u) << i;
    }
    *out = value;
    return 1;
}

/*
 * Decode one HID usage value according to a control's kind, logical range,
 * target range, and field width. Negative logical bounds imply a signed
 * two's-complement field of bit_size bits; non-negative bounds leave the
 * field unsigned. Buttons map to 0..1, hats to 1..8, absolute axes to the
 * supplied target range, and relative axes preserve raw deltas clamped to
 * int32. Returns 0 for invalid kinds/ranges/widths without writing *out.
 */
static inline int tactus_hid_decode_value(
    tactus_control_kind kind,
    int32_t logical_min,
    int32_t logical_max,
    int32_t target_min,
    int32_t target_max,
    unsigned bit_size,
    uint32_t raw,
    int32_t *out) {
    if (!out) return 0;
    int64_t raw_value;
    if (logical_min < 0) {
        if (bit_size == 0 || bit_size > 32) return 0;
        uint32_t value = raw;
        if (bit_size < 32u) {
            const uint32_t mask = (UINT32_C(1) << bit_size) - 1u;
            value &= mask;
            if ((value & (UINT32_C(1) << (bit_size - 1u))) != 0) {
                value |= ~mask;
            }
        }
        raw_value = (int64_t)(int32_t)value;
    } else {
        raw_value = (int64_t)raw;
    }

    int32_t value = 0;
    switch (kind) {
        case TACTUS_CONTROL_KIND_BUTTON:
            if (!tactus_normalize_axis(
                    raw_value, logical_min, logical_max, 0, 1, &value)) {
                return 0;
            }
            break;
        case TACTUS_CONTROL_KIND_HAT:
            if (!tactus_normalize_axis(
                    raw_value, logical_min, logical_max, 1, 8, &value)) {
                return 0;
            }
            break;
        case TACTUS_CONTROL_KIND_ABSOLUTE_AXIS:
            if (!tactus_normalize_axis(
                    raw_value, logical_min, logical_max,
                    target_min, target_max, &value)) {
                return 0;
            }
            break;
        case TACTUS_CONTROL_KIND_RELATIVE_AXIS:
            if (raw_value > INT32_MAX) raw_value = INT32_MAX;
            if (raw_value < INT32_MIN) raw_value = INT32_MIN;
            value = (int32_t)raw_value;
            break;
        default:
            return 0;
    }
    *out = value;
    return 1;
}

/*
 * Shared HID usage interpretation used by HID transport backends and tests.
 * Platform backends still own discovery, report delivery, permissions, and
 * native output transport; these helpers keep device classification and
 * control-role mapping identical across transports.
 */
uint32_t tactus_hid_device_class(uint32_t page, uint32_t usage);
tactus_control_role tactus_hid_keyboard_usage_to_role(uint32_t usage);
uint32_t tactus_hid_keyboard_role_to_usage(tactus_control_role role);
tactus_control_role tactus_hid_consumer_usage_to_role(uint32_t usage);
tactus_control_role tactus_hid_gamepad_button_to_role(uint32_t usage);
tactus_control_role tactus_hid_pointer_button_to_role(uint32_t usage);
tactus_control_role tactus_hid_control_role(
    uint32_t class_flags, uint32_t page, uint32_t usage, int axis);

/* Clock override for deterministic C tests. Not thread-safe with live input. */
void tactus_test_clock_set(uint64_t ns);
void tactus_test_clock_clear(void);

/* Fake backend helpers for deterministic tests (requires TACTUS_BACKEND_FAKE).
 * add/remove/set_resync wait until the input thread processed the command;
 * submit_frame is asynchronous and ordered before a later barrier. */
int tactus_fake_add_device(
    tactus *input, const tactus_device_desc *desc, uint32_t *device_id);
int tactus_fake_remove_device(tactus *input, uint32_t device_id);
int tactus_fake_submit_frame(
    tactus *input,
    uint32_t device_id,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_frame_entry *entries,
    size_t count);
int tactus_fake_set_resync(
    tactus *input,
    uint32_t device_id,
    const tactus_frame_entry *entries,
    size_t count);
int tactus_fake_submit_contact(
    tactus *input,
    uint32_t device_id,
    uint64_t timestamp_ns,
    const tactus_contact_event *contact);
int tactus_fake_submit_gesture(
    tactus *input,
    uint32_t device_id,
    uint64_t timestamp_ns,
    const tactus_gesture_event *gesture);
int tactus_fake_submit_text(
    tactus *input,
    uint32_t device_id,
    uint64_t timestamp_ns,
    uint32_t codepoint);
uint32_t tactus_fake_output_count(tactus *input);
int tactus_fake_last_output(
    tactus *input,
    uint32_t *device_id,
    uint32_t *output_id,
    int32_t *value,
    int32_t *high,
    uint32_t *duration_ms,
    size_t *report_size);
/* Wait until every prior command and pending capture transition has been
 * handled by the input thread. timeout_ms == 0 waits forever. Returns 0 on
 * success, -1 on timeout or invalid input. */
int tactus_fake_barrier(tactus *input, uint32_t timeout_ms);
/* Stop the input thread before it handles the next capture transition so a
 * test can publish rapid leave/re-enter transitions deterministically. */
void tactus_fake_pause(tactus *input);
void tactus_fake_resume(tactus *input);

/* Platform backend descriptors and mapping helpers (compiled on demand). */
#ifdef TACTUS_HAS_X11
extern const tactus_backend_ops tactus_x11_ops;
tactus_control_role tactus_x11_keycode_to_role(unsigned keycode);
tactus_control_role tactus_x11_button_to_role(unsigned button);
/* Fills vertical/horizontal wheel deltas for buttons 4-7 and returns 1. */
int tactus_x11_button_to_wheel(
    unsigned button, int32_t *vertical, int32_t *horizontal);
#endif

#ifdef TACTUS_HAS_WIN32
extern const tactus_backend_ops tactus_win32_ops;
tactus_control_role tactus_win32_raw_key_role(
    unsigned vkey, unsigned make_code, unsigned flags);
tactus_control_role tactus_win32_mouse_button_to_role(unsigned flag);
#endif

#ifdef TACTUS_HAS_EVDEV
extern const tactus_backend_ops tactus_evdev_ops;
tactus_control_role tactus_evdev_keycode_to_role(unsigned keycode);
tactus_control_role tactus_evdev_button_to_role(unsigned button);
tactus_control_role tactus_evdev_gamepad_button_to_role(unsigned button);
uint32_t tactus_evdev_keycode_to_hid_usage(unsigned keycode);
uint32_t tactus_evdev_media_keycode_to_hid_usage(unsigned keycode);
#endif

#ifdef TACTUS_HAS_WAYLAND
extern const tactus_backend_ops tactus_wayland_ops;
tactus_control_role tactus_wayland_keycode_to_role(unsigned keycode);
#endif

#ifdef TACTUS_HAS_MACOS
extern const tactus_backend_ops tactus_macos_ops;
tactus_control_role tactus_macos_hid_usage_to_role(uint32_t usage);
tactus_control_role tactus_macos_hid_button_to_role(unsigned usage);
#endif

/* Fake backend descriptor (always compiled). */
extern const tactus_backend_ops tactus_fake_ops;

#endif /* TACTUS_INTERNAL_H */
