/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Optional public test seam for the deterministic fake backend.
 * Include only in tests and tools. The fake backend is never selected by AUTO.
 */
#ifndef TACTUS_FAKE_H
#define TACTUS_FAKE_H

#include "tactus_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Add a device descriptor synchronously on a fake handle. Returns 0 and
 * optionally writes its new device_id, or -1 for NULL/invalid/non-fake input.
 * The descriptor is copied; strings need not outlive the call.
 */
TACT_API int tact_fake_add_device(
    tact *input, const tact_device_desc *desc, uint32_t *device_id);
/*
 * Remove a fake device synchronously; active capture emits synthetic
 * neutralization before removal. Returns 0 or -1 for invalid/unknown inputs.
 */
TACT_API int tact_fake_remove_device(tact *input, uint32_t device_id);
/*
 * Queue one normalized scalar frame asynchronously for input-thread dispatch.
 * timestamp_ns is on tact_now_ns()'s clock; frame 0 assigns the next frame.
 * Returns 0 once queued or -1 for invalid arguments/non-fake handle.
 */
TACT_API int tact_fake_submit_frame(
    tact *input, uint32_t device_id, uint64_t timestamp_ns, uint32_t frame,
    const tact_frame_entry *entries, size_t count);
/*
 * Timed variant of tact_fake_submit_frame(); copies provenance metadata.
 * Zero time fields use the current clock; RECEIPT forces receipt timing.
 */
TACT_API int tact_fake_submit_frame_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    uint32_t frame, const tact_frame_entry *entries, size_t count);
/* Queue a contact event built from timestamp_ns/contact; returns 0 or -1. */
TACT_API int tact_fake_submit_contact(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    const tact_contact_event *contact);
/* Timed variant of tact_fake_submit_contact(); copies provenance time. */
TACT_API int tact_fake_submit_contact_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    const tact_contact_event *contact);
/* Queue a gesture event; same argument/null/return rules as contact. */
TACT_API int tact_fake_submit_gesture(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    const tact_gesture_event *gesture);
/* Timed variant of tact_fake_submit_gesture(); copies provenance time. */
TACT_API int tact_fake_submit_gesture_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    const tact_gesture_event *gesture);
/* Queue one Unicode scalar text event; returns 0 queued or -1 invalid. */
TACT_API int tact_fake_submit_text(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    uint32_t codepoint);
/* Timed variant of tact_fake_submit_text(); copies provenance time. */
TACT_API int tact_fake_submit_text_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    uint32_t codepoint);
/*
 * Replace configured RESYNC entries replayed on the next capture entry.
 * Entries are copied; count 0 clears resync state. Returns 0 or -1.
 */
TACT_API int tact_fake_set_resync(
    tact *input, uint32_t device_id,
    const tact_frame_entry *entries, size_t count);
/* Count output callbacks processed by the fake input thread; 0 for NULL. */
TACT_API uint32_t tact_fake_output_count(tact *input);
/*
 * Read the last fake output callback by value. Output pointers may be NULL.
 * Returns 0 when an output was recorded, -1 for NULL input or none.
 */
TACT_API int tact_fake_last_output(
    tact *input, uint32_t *device_id, uint32_t *output_id,
    int32_t *value, int32_t *high, uint32_t *duration_ms,
    size_t *report_size);
/*
 * Wait until prior commands and capture transitions are processed. timeout_ms
 * 0 waits indefinitely; returns 0 on success, -1 on timeout/invalid handle.
 */
TACT_API int tact_fake_barrier(tact *input, uint32_t timeout_ms);
/* Pause fake input dispatch so capture transitions are observable; NULL no-op. */
TACT_API void tact_fake_pause(tact *input);
/* Resume paused fake input dispatch; NULL no-op. */
TACT_API void tact_fake_resume(tact *input);

#ifdef __cplusplus
}
#endif

#endif /* TACTUS_FAKE_H */
