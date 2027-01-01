/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Lightweight test-backend benchmark/smoke harness.
 * Measures batched frame submission and drain throughput without requiring
 * real input hardware. Pass an iteration count as argv[1] (default 50000).
 */
#include "../src/tactus_internal.h"
#include "tactus_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

static uint64_t bench_now_ns(void) {
#if defined(_WIN32)
    static LARGE_INTEGER freq;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (uint64_t)((double)now.QuadPart * 1e9 / (double)freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
#endif
}

int main(int argc, char **argv) {
    unsigned long iterations = 50000;
    if (argc > 1) {
        char *end = NULL;
        const unsigned long parsed = strtoul(argv[1], &end, 10);
        if (end && *end == '\0' && parsed > 0) iterations = parsed;
    }

    tact_config config = tact_config_default();
    config.backend = TACT_BACKEND_TEST;
    tact *input = tact_open(&config);
    if (!input) {
        fprintf(stderr, "bench: tact_open failed\n");
        return 1;
    }
    if (tact_set_capture(input, 1, 1) != 0) {
        fprintf(stderr, "bench: tact_set_capture failed\n");
        tact_close(input);
        return 1;
    }

    const tactus_control_desc controls[] = {
        {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_POINTER_X,
            .native_type = 1u,
            .native_code = 1u,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .name = "X",
            .unit = "px",
        },
        {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_POINTER_Y,
            .native_type = 1u,
            .native_code = 2u,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .name = "Y",
            .unit = "px",
        },
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_POINTER_BUTTON_LEFT,
            .native_type = 1u,
            .native_code = 3u,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "Left",
        },
    };
    const tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_POINTER,
        .vendor_id = 0x1234u,
        .product_id = 0x0001u,
        .bus = 1u,
        .name = "Benchmark Pointer",
        .controls = controls,
        .control_count = (uint32_t)(sizeof(controls) / sizeof(controls[0])),
    };
    uint32_t device_id = 0;
    if (tact_test_add_device(input, &desc, &device_id) != 0) {
        fprintf(stderr, "bench: test add failed\n");
        tact_close(input);
        return 1;
    }

    tact_event events[256];
    /* Drain the DEVICE_ADDED event before starting measurements. */
    while (tact_drain(input, events, 256) == 256) {}

    const size_t batch_frames = 64;
    const tactus_frame_entry entries[] = {
        { .control_id = 1u, .value = 3, .flags = 0 },
        { .control_id = 2u, .value = -2, .flags = 0 },
        { .control_id = 3u, .value = 1, .flags = 0 },
    };
    uint64_t total_events = 0;
    const uint64_t start = bench_now_ns();
    unsigned long frame = 0;
    while (frame < iterations) {
        const unsigned long chunk = (iterations - frame < batch_frames)
            ? (iterations - frame)
            : batch_frames;
        for (unsigned long i = 0; i < chunk; ++i) {
            if (tact_test_submit_frame(
                    input, device_id, 0, 0,
                    entries, sizeof(entries) / sizeof(entries[0])) != 0) {
                fprintf(stderr, "bench: submit failed\n");
                tact_close(input);
                return 1;
            }
        }
        if (tact_test_barrier(input, 5000) != 0) {
            fprintf(stderr, "bench: barrier failed\n");
            tact_close(input);
            return 1;
        }
        size_t got;
        while ((got = tact_drain(input, events, 256)) > 0) {
            total_events += got;
        }
        frame += chunk;
    }
    const uint64_t elapsed = bench_now_ns() - start;
    tact_statistics stats;
    const uint64_t dropped =
        tact_statistics_get(input, &stats) == 0 ? stats.dropped : 0;
    const double seconds = (double)elapsed / 1e9;
    const double rate = seconds > 0.0 ? (double)total_events / seconds : 0.0;
    const double ns_per_event =
        total_events > 0 ? (double)elapsed / (double)total_events : 0.0;
    printf("bench: frames=%lu events=%llu dropped=%llu elapsed_ns=%llu "
           "ns_per_event=%.1f events_per_sec=%.0f\n",
           frame, (unsigned long long)total_events,
           (unsigned long long)dropped, (unsigned long long)elapsed,
           ns_per_event, rate);
    tact_close(input);
    return dropped == 0 ? 0 : 2;
}
