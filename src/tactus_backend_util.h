/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Internal helpers shared by compiled-in backends. Not installed. Built-in
 * backends use the same public tact_backend_ops/tact_host contract as
 * out-of-tree backends; this header only wraps host callbacks and shared
 * mapping/timestamp helpers so the platform files do not include core guts.
 */
#ifndef TACTUS_BACKEND_UTIL_H
#define TACTUS_BACKEND_UTIL_H

#include "tactus_backend.h"

#include <limits.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define TACTUS_MAX_CONTACTS 64u

/* Internal aliases for public descriptor/submission types. */
typedef tact_control_desc tactus_control_desc;
typedef tact_output_desc tactus_output_desc;
typedef tact_device_desc tactus_device_desc;
typedef tact_frame_entry tactus_frame_entry;
typedef tact_submit_time tactus_submit_time;

/* Core utility functions defined in tactus.c/tactus_hid.c. */
int tactus_timestamp_from_usec(uint64_t usec, uint64_t *out_ns);
int tactus_timestamp_from_timespec(
    int64_t sec, int64_t usec, uint64_t *out_ns);
int tactus_timestamp_from_ticks(
    uint64_t ticks, uint64_t numer, uint64_t denom, uint64_t *out_ns);

uint32_t tactus_hid_device_class(uint32_t page, uint32_t usage);
tact_control_role tactus_hid_keyboard_usage_to_role(uint32_t usage);
uint32_t tactus_hid_keyboard_role_to_usage(tact_control_role role);
tact_control_role tactus_hid_consumer_usage_to_role(uint32_t usage);
tact_control_role tactus_hid_gamepad_button_to_role(uint32_t usage);
tact_control_role tactus_hid_pointer_button_to_role(uint32_t usage);
tact_control_role tactus_hid_control_role(
    uint32_t class_flags, uint32_t page, uint32_t usage, int axis);

#ifndef TACTUS_INTERNAL_H
/* Shared fixed-point normalization for internal tests and platform maps. */
static inline int tactus_normalize_axis(
    int64_t raw,
    int32_t logical_min,
    int32_t logical_max,
    int32_t target_min,
    int32_t target_max,
    int32_t *out) {
    return tact_normalize_axis(
        raw, logical_min, logical_max, target_min, target_max, out);
}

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

static inline int tactus_hid_decode_value(
    tact_control_kind kind,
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
        case TACT_CONTROL_KIND_BUTTON:
            if (!tact_normalize_axis(
                    raw_value, logical_min, logical_max, 0, 1, &value)) {
                return 0;
            }
            break;
        case TACT_CONTROL_KIND_HAT:
            if (!tact_normalize_axis(
                    raw_value, logical_min, logical_max, 1, 8, &value)) {
                return 0;
            }
            break;
        case TACT_CONTROL_KIND_ABSOLUTE_AXIS:
            if (!tact_normalize_axis(
                    raw_value, logical_min, logical_max,
                    target_min, target_max, &value)) {
                return 0;
            }
            break;
        case TACT_CONTROL_KIND_RELATIVE_AXIS:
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

#endif /* !TACTUS_INTERNAL_H */

/* Host callback wrappers. host must stay valid for the backend lifetime. */
static inline uint64_t tactus_backend_now_ns(const tact_host *host) {
    return host && host->now_ns ? host->now_ns(host->user_data) : 0;
}

static inline int tactus_backend_stopping(const tact_host *host) {
    return host && host->stopping ? host->stopping(host->user_data) : 0;
}

static inline uint32_t tactus_backend_device_id(
    const tact_host *host, const tactus_device_token *device) {
    return host && host->device_id ? host->device_id(device) : 0;
}

static inline tactus_device_token *tactus_backend_register_device(
    const tact_host *host, const tact_device_desc *desc) {
    return host && host->register_device
        ? host->register_device(host->user_data, desc) : NULL;
}

static inline tactus_device_token *tactus_backend_register_device_deferred(
    const tact_host *host, const tact_device_desc *desc) {
    return host && host->register_device_deferred
        ? host->register_device_deferred(host->user_data, desc) : NULL;
}

static inline void tactus_backend_publish_device_added(
    const tact_host *host, tactus_device_token *device) {
    if (host && host->publish_device_added) {
        host->publish_device_added(host->user_data, device);
    }
}

static inline int tactus_backend_discard_device(
    const tact_host *host, tactus_device_token *device) {
    return host && host->discard_device
        ? host->discard_device(host->user_data, device) : -1;
}

static inline int tactus_backend_unregister_device(
    const tact_host *host, tactus_device_token *device) {
    return host && host->unregister_device
        ? host->unregister_device(host->user_data, device) : -1;
}

static inline tact_submit_time tactus_backend_receipt_time(
    const tact_host *host, uint64_t timestamp_ns) {
    if (timestamp_ns == 0) timestamp_ns = tactus_backend_now_ns(host);
    const tact_submit_time time = {
        .event_ns = timestamp_ns,
        .receipt_ns = timestamp_ns,
        .source = TACT_TIMESTAMP_RECEIPT,
        .resolution_ns = 0,
    };
    return time;
}

static inline void tactus_backend_submit_frame(
    const tact_host *host,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tact_frame_entry *entries,
    size_t count) {
    if (!host || !host->submit_frame) return;
    const tact_submit_time time =
        tactus_backend_receipt_time(host, timestamp_ns);
    host->submit_frame(
        host->user_data, device, &time, frame, entries, count);
}

static inline void tactus_backend_submit_frame_timed(
    const tact_host *host,
    tactus_device_token *device,
    const tact_submit_time *time,
    uint32_t frame,
    const tact_frame_entry *entries,
    size_t count) {
    if (host && host->submit_frame) {
        host->submit_frame(
            host->user_data, device, time, frame, entries, count);
    }
}

static inline void tactus_backend_submit_contact(
    const tact_host *host,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tact_contact_event *contact) {
    if (!host || !host->submit_contact) return;
    const tact_submit_time time =
        tactus_backend_receipt_time(host, timestamp_ns);
    host->submit_contact(
        host->user_data, device, &time, frame, contact);
}

static inline void tactus_backend_submit_contact_timed(
    const tact_host *host,
    tactus_device_token *device,
    const tact_submit_time *time,
    uint32_t frame,
    const tact_contact_event *contact) {
    if (host && host->submit_contact) {
        host->submit_contact(
            host->user_data, device, time, frame, contact);
    }
}

static inline void tactus_backend_submit_gesture(
    const tact_host *host,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tact_gesture_event *gesture) {
    if (!host || !host->submit_gesture) return;
    const tact_submit_time time =
        tactus_backend_receipt_time(host, timestamp_ns);
    host->submit_gesture(
        host->user_data, device, &time, frame, gesture);
}

static inline void tactus_backend_submit_gesture_timed(
    const tact_host *host,
    tactus_device_token *device,
    const tact_submit_time *time,
    uint32_t frame,
    const tact_gesture_event *gesture) {
    if (host && host->submit_gesture) {
        host->submit_gesture(
            host->user_data, device, time, frame, gesture);
    }
}

static inline void tactus_backend_submit_text(
    const tact_host *host,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    uint32_t codepoint) {
    if (!host || !host->submit_text) return;
    const tact_submit_time time =
        tactus_backend_receipt_time(host, timestamp_ns);
    host->submit_text(
        host->user_data, device, &time, frame, codepoint);
}

static inline void tactus_backend_submit_text_timed(
    const tact_host *host,
    tactus_device_token *device,
    const tact_submit_time *time,
    uint32_t frame,
    uint32_t codepoint) {
    if (host && host->submit_text) {
        host->submit_text(
            host->user_data, device, time, frame, codepoint);
    }
}

static inline void tactus_backend_set_timestamp_hint(
    const tact_host *host, uint32_t source, uint32_t resolution_ns) {
    if (host && host->set_timestamp_hint) {
        host->set_timestamp_hint(host->user_data, source, resolution_ns);
    }
}

static inline void tactus_backend_append_diagnostic(
    const tact_host *host, const char *line) {
    if (host && host->append_diagnostic) {
        host->append_diagnostic(host->user_data, line);
    }
}

#endif /* TACTUS_BACKEND_UTIL_H */
