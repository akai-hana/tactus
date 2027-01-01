/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus 3.0.0 test runner. Test groups live in the test_tactus_*.c files and
 * share the internal harness in test_tactus_common.h.
 */
#include "test_tactus_common.h"

/* ------------------------------------------------------------------------- */
/* Test runner                                                               */
/* ------------------------------------------------------------------------- */

typedef struct test_entry {
    const char *name;
    int (*run)(void);
} test_entry;

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const test_entry tests[] = {
        {"constants_and_helpers", test_constants_and_helpers},
        {"normalize_axis", test_normalize_axis},
        {"hid_helpers", test_hid_helpers},
        {"hid_usage_mapping", test_hid_usage_mapping},
        {"clock", test_clock},
        {"backend_selection", test_backend_selection},
        {"backend_fallback", test_backend_fallback},
        {"synthetic_8khz_stress", test_synthetic_8khz_stress},
        {"timestamp_metadata", test_timestamp_metadata},
        {"ring", test_ring},
        {"ring_telemetry", test_ring_telemetry},
        {"device_snapshots", test_device_snapshots},
        {"removal_rules", test_removal_rules},
        {"deferred_registration", test_deferred_registration},
        {"normalization_and_frames", test_normalization_and_frames},
        {"capture_and_resync", test_capture_and_resync},
        {"capture_rapid_reentry", test_capture_rapid_reentry},
        {"contacts_gestures_text_outputs", test_contacts_gestures_text_outputs},
        {"output_validation", test_output_validation},
        {"reserve_end_to_end", test_reserve_end_to_end},
        {"concurrent_snapshots", test_concurrent_snapshots},
        {"hooks_and_caller_driven", test_hooks_and_caller_driven},
#ifdef TACTUS_HAS_EVDEV
        {"evdev_mapping", test_evdev_mapping},
#endif
#ifdef TACTUS_HAS_WAYLAND
        {"wayland_mapping", test_wayland_mapping},
#endif
#ifdef TACTUS_HAS_X11
        {"x11_mapping", test_x11_mapping},
#endif
#ifdef TACTUS_HAS_WIN32
        {"win32_mapping", test_win32_mapping},
#endif
#ifdef TACTUS_HAS_MACOS
        {"macos_mapping", test_macos_mapping},
#endif
    };

    int failed = 0;
    for (size_t i = 0; i < ARRAY_LEN(tests); ++i) {
        const int rc = tests[i].run();
        if (rc != 0) {
            fprintf(stderr, "test %s failed\n", tests[i].name);
            ++failed;
        } else {
            printf("ok %s\n", tests[i].name);
        }
    }
    if (failed != 0) {
        fprintf(stderr, "%d test group(s) failed\n", failed);
        return 1;
    }
    printf("all %zu test groups passed\n", ARRAY_LEN(tests));
    return 0;
}
