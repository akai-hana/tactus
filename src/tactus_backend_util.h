/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Internal helpers shared by compiled-in backends. Not installed. Built-in
 * backends use the same public tact_backend_ops/tact_host contract as
 * out-of-tree backends; this header only wraps host callbacks and shared
 * mapping/timestamp helpers so the platform files do not include core guts.
 */
#ifndef TACTUS_BACKEND_UTIL_H
#define TACTUS_BACKEND_UTIL_H

#include "tactus_common.h"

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
