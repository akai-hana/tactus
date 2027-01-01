/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Optional public test seam for the deterministic test backend.
 * Include only in tests and tools. The test backend is never selected by AUTO.
 */
#ifndef TACTUS_TEST_H
#define TACTUS_TEST_H

#include "tactus_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Add a device descriptor synchronously on a test handle. Returns 0 and
 * optionally writes its new device_id, or -1 for NULL/invalid/non-test input.
 * The descriptor is copied; strings need not outlive the call.
 */
TACT_API int tact_test_add_device(
    tact *input, const tact_device_desc *desc, uint32_t *device_id);
/*
 * Remove a test device synchronously; active capture emits synthetic
 * neutralization before removal. Returns 0 or -1 for invalid/unknown inputs.
 */
TACT_API int tact_test_remove_device(tact *input, uint32_t device_id);
/*
 * Queue one normalized scalar frame asynchronously for input-thread dispatch.
 * timestamp_ns is on tact_now_ns()'s clock; frame 0 assigns the next frame.
 * Returns 0 once queued or -1 for invalid arguments/non-test handle.
 */
TACT_API int tact_test_submit_frame(
    tact *input, uint32_t device_id, uint64_t timestamp_ns, uint32_t frame,
    const tact_frame_entry *entries, size_t count);
/*
 * Timed variant of tact_test_submit_frame(); copies provenance metadata.
 * Zero time fields use the current clock; RECEIPT forces receipt timing.
 */
TACT_API int tact_test_submit_frame_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    uint32_t frame, const tact_frame_entry *entries, size_t count);
/* Queue a contact event built from timestamp_ns/contact; returns 0 or -1. */
TACT_API int tact_test_submit_contact(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    const tact_contact_event *contact);
/* Timed variant of tact_test_submit_contact(); copies provenance time. */
TACT_API int tact_test_submit_contact_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    const tact_contact_event *contact);
/* Queue a gesture event; same argument/null/return rules as contact. */
TACT_API int tact_test_submit_gesture(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    const tact_gesture_event *gesture);
/* Timed variant of tact_test_submit_gesture(); copies provenance time. */
TACT_API int tact_test_submit_gesture_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    const tact_gesture_event *gesture);
/* Queue one Unicode scalar text event; returns 0 queued or -1 invalid. */
TACT_API int tact_test_submit_text(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    uint32_t codepoint);
/* Timed variant of tact_test_submit_text(); copies provenance time. */
TACT_API int tact_test_submit_text_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    uint32_t codepoint);
/*
 * Replace configured RESYNC entries replayed on the next capture entry.
 * Entries are copied; count 0 clears resync state. Returns 0 or -1.
 */
TACT_API int tact_test_set_resync(
    tact *input, uint32_t device_id,
    const tact_frame_entry *entries, size_t count);
/* Count output callbacks processed by the test input thread; 0 for NULL. */
TACT_API uint32_t tact_test_output_count(tact *input);
/*
 * Read the last test output callback by value. Output pointers may be NULL.
 * Returns 0 when an output was recorded, -1 for NULL input or none.
 */
TACT_API int tact_test_last_output(
    tact *input, uint32_t *device_id, uint32_t *output_id,
    int32_t *value, int32_t *high, uint32_t *duration_ms,
    size_t *report_size);
/*
 * Wait until prior commands and capture transitions are processed. timeout_ms
 * < 0 waits indefinitely, 0 polls once, positive bounds the wait. Returns 0 on
 * success and -1 on timeout or invalid handle.
 */
TACT_API int tact_test_barrier(tact *input, int timeout_ms);
/* Pause test input dispatch so capture transitions are observable; NULL no-op. */
TACT_API void tact_test_pause(tact *input);
/* Resume paused test input dispatch; NULL no-op. */
TACT_API void tact_test_resume(tact *input);

#ifdef __cplusplus
}
#endif

#endif /* TACTUS_TEST_H */
