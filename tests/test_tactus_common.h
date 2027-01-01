/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Shared harness for the split Tactus test translation units: internal
 * contract includes, platform headers, event/device helpers, and declarations
 * for every test group invoked by test_tactus.c.
 */
#ifndef TACTUS_TEST_COMMON_H
#define TACTUS_TEST_COMMON_H

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "../src/tactus_internal.h"
#include "tactus_test.h"
#include "test_util.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#endif

#if defined(TACTUS_HAS_EVDEV) || defined(TACTUS_HAS_WAYLAND) || \
    defined(TACTUS_HAS_X11)
#include <linux/input-event-codes.h>
#endif

static inline int expect_event(
    const tact_event *e,
    uint32_t type,
    uint32_t flags,
    uint32_t device_id,
    uint32_t control_id,
    tact_control_role role,
    int32_t value,
    uint32_t frame) {
    return e->type == type && e->flags == flags && e->device_id == device_id &&
           e->control_id == control_id && e->role == role &&
           e->value == value && e->frame == frame;
}

static inline tact *open_backend(tact_backend backend) {
    tact_config config = tact_config_default();
    config.backend = backend;
    return tact_open(&config);
}

static inline tact *new_test(void) {
    return open_backend(TACT_BACKEND_TEST);
}

static inline uint64_t dropped_count(const tact *input) {
    tact_statistics stats;
    if (tact_statistics_get(input, &stats) != 0) return 0;
    return stats.dropped;
}

/* Test backend with capture already enabled and a barrier drained. */
static inline tact *new_captured_test(void) {
    tact *t = new_test();
    if (!t) return NULL;
    if (tact_set_capture(t, 1, 1) != 0 || tact_test_barrier(t, -1) != 0) {
        tact_close(t);
        return NULL;
    }
    return t;
}

int test_constants_and_helpers(void);
int test_normalize_axis(void);
int test_hid_helpers(void);
int test_hid_usage_mapping(void);
int test_clock(void);
int test_backend_selection(void);
int test_backend_fallback(void);
int test_synthetic_8khz_stress(void);
int test_timestamp_metadata(void);
int test_ring(void);
int test_ring_telemetry(void);
int test_device_snapshots(void);
int test_removal_rules(void);
int test_deferred_registration(void);
int test_normalization_and_frames(void);
int test_capture_and_resync(void);
int test_capture_rapid_reentry(void);
int test_contacts_gestures_text_outputs(void);
int test_output_validation(void);
int test_reserve_end_to_end(void);
int test_concurrent_snapshots(void);
int test_hooks_and_caller_driven(void);
int test_evdev_mapping(void);
int test_wayland_mapping(void);
int test_x11_mapping(void);
int test_win32_mapping(void);
int test_macos_mapping(void);

#endif /* TACTUS_TEST_COMMON_H */
