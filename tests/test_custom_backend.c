/* SPDX-License-Identifier: MPL-2.0 */
/*
 * External-backend integration test. This file intentionally includes only
 * public headers and links the installed-style production library; it never
 * includes src/tactus_internal.h or reaches into core state.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <tactus.h>
#include <tactus_backend.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#endif

static int failures;
#define TEST_FAIL(...) do { \
    fprintf(stderr, __VA_ARGS__); \
    failures++; \
} while (0)
#include "test_util.h"

typedef struct wait_state {
    const tact_host *host;
    int woken;
    int stop_requested;
#ifdef _WIN32
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE cond;
#else
    pthread_mutex_t lock;
    pthread_cond_t cond;
#endif
} wait_state;

static void wait_lock(wait_state *s) {
#ifdef _WIN32
    EnterCriticalSection(&s->lock);
#else
    pthread_mutex_lock(&s->lock);
#endif
}

static void wait_unlock(wait_state *s) {
#ifdef _WIN32
    LeaveCriticalSection(&s->lock);
#else
    pthread_mutex_unlock(&s->lock);
#endif
}

static void wait_signal(wait_state *s) {
#ifdef _WIN32
    WakeAllConditionVariable(&s->cond);
#else
    pthread_cond_broadcast(&s->cond);
#endif
}

static void wait_sleep_ms(wait_state *s, uint32_t timeout_ms) {
#ifdef _WIN32
    SleepConditionVariableCS(&s->cond, &s->lock, timeout_ms);
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(timeout_ms / 1000u);
    ts.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    (void)pthread_cond_timedwait(&s->cond, &s->lock, &ts);
#endif
}

static void wait_sleep(wait_state *s) {
    wait_sleep_ms(s, 100);
}

static void sleep_ms(unsigned ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = { .tv_sec = ms / 1000,
                           .tv_nsec = (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
#endif
}

static const tact_control_desc custom_controls[] = {
    {
        .kind = TACT_CONTROL_KIND_BUTTON,
        .role = TACT_ROLE_GAMEPAD_SOUTH,
        .min_value = 0,
        .max_value = 1,
        .neutral_value = 0,
        .initial_value = 0,
        .initial_valid = 1,
        .name = "Custom South",
    },
};

static const tact_output_desc custom_outputs[] = {
    {
        .kind = TACT_OUTPUT_KIND_LED,
        .min_value = 0,
        .max_value = 255,
        .report_size = 1,
        .name = "Custom LED",
    },
    {
        .kind = TACT_OUTPUT_KIND_RUMBLE,
        .min_value = 0,
        .max_value = 65535,
        .report_size = 0,
        .name = "Custom Rumble",
    },
    {
        .kind = TACT_OUTPUT_KIND_OUTPUT_REPORT,
        .min_value = 0,
        .max_value = 255,
        .report_size = 2,
        .name = "Custom Report",
    },
};

static const tact_host *active_host;

static int custom_start(
    const tact_host *host, void **out_state, char *error, size_t error_cap) {
    if (!host || host->abi_version != TACT_BACKEND_ABI_VERSION ||
        !host->register_device || !host->submit_frame ||
        !host->append_diagnostic) {
        snprintf(error, error_cap, "bad host table");
        return -1;
    }
    wait_state *s = (wait_state *)calloc(1, sizeof(*s));
    if (!s) {
        snprintf(error, error_cap, "state allocation failed");
        return -1;
    }
    s->host = host;
#ifdef _WIN32
    InitializeCriticalSection(&s->lock);
    InitializeConditionVariable(&s->cond);
#else
    pthread_mutex_init(&s->lock, NULL);
    pthread_cond_init(&s->cond, NULL);
#endif
    const tact_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 0x1234,
        .product_id = 0x5678,
        .bus = 3,
        .name = "External Test Pad",
        .controls = custom_controls,
        .control_count = 1,
        .max_contacts = 0,
        .outputs = custom_outputs,
        .output_count = 3,
    };
    tactus_device_token *device = host->register_device(host->user_data, &desc);
    if (!device) {
        snprintf(error, error_cap, "device registration failed");
        free(s);
        return -1;
    }
    host->append_diagnostic(host->user_data, "custom startup note");
    active_host = host;
    *out_state = s;
    return 0;
}

static void custom_stop(void *state) {
    wait_state *s = (wait_state *)state;
    if (!s) return;
    if (active_host == s->host) active_host = NULL;
#ifdef _WIN32
    DeleteCriticalSection(&s->lock);
#else
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->lock);
#endif
    free(s);
}

static void custom_wake(void *state) {
    wait_state *s = (wait_state *)state;
    if (!s) return;
    wait_lock(s);
    s->woken = 1;
    wait_signal(s);
    wait_unlock(s);
}

static void custom_wait(void *state, int timeout_ms) {
    wait_state *s = (wait_state *)state;
    if (!s) return;
    wait_lock(s);
#ifdef _WIN32
    const ULONGLONG deadline = timeout_ms < 0
        ? 0 : GetTickCount64() + (ULONGLONG)timeout_ms;
    while (!s->woken && !s->host->stopping(s->host->user_data)) {
        if (timeout_ms < 0) {
            wait_sleep(s);
        } else if (timeout_ms == 0) {
            break;
        } else {
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline) break;
            const ULONGLONG remaining = deadline - now;
            wait_sleep_ms(s, remaining > 100 ? 100u : (uint32_t)remaining);
        }
    }
#else
    struct timespec deadline;
    if (timeout_ms >= 0) {
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += (time_t)(timeout_ms / 1000);
        deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec += 1;
            deadline.tv_nsec -= 1000000000L;
        }
    }
    while (!s->woken && !s->host->stopping(s->host->user_data)) {
        if (timeout_ms < 0) {
            wait_sleep(s);
        } else if (timeout_ms == 0) {
            break;
        } else {
            struct timespec now;
            clock_gettime(CLOCK_REALTIME, &now);
            if (now.tv_sec > deadline.tv_sec ||
                (now.tv_sec == deadline.tv_sec &&
                 now.tv_nsec >= deadline.tv_nsec)) {
                break;
            }
            const int64_t remaining_ns =
                ((int64_t)deadline.tv_sec - (int64_t)now.tv_sec) * 1000000000LL +
                ((int64_t)deadline.tv_nsec - (int64_t)now.tv_nsec);
            uint32_t wait_ms = 100;
            if (remaining_ns < (int64_t)wait_ms * 1000000LL) {
                wait_ms = (uint32_t)((remaining_ns + 999999LL) / 1000000LL);
                if (wait_ms == 0) wait_ms = 1;
            }
            wait_sleep_ms(s, wait_ms);
        }
    }
#endif
    s->woken = 0;
    wait_unlock(s);
}

static int custom_output_scalar(
    void *state, uint32_t device_id, uint32_t output_id, int32_t value) {
    (void)state;
    return device_id != 0 && output_id == 1 && value >= 0 && value <= 255
               ? 0
               : -1;
}

static int custom_rumble(
    void *state, uint32_t device_id, int32_t low, int32_t high,
    uint32_t duration_ms) {
    (void)state;
    (void)device_id;
    (void)low;
    (void)high;
    return duration_ms == 999u ? -7 : 0;
}

static int custom_output_report(
    void *state, uint32_t device_id, uint32_t output_id,
    const uint8_t *data, size_t size) {
    (void)state;
    return device_id != 0 && output_id == 3 && data && size == 2 ? 0 : -1;
}

static const tact_backend_ops custom_ops = {
    .abi_version = TACT_BACKEND_ABI_VERSION,
    .name = "external-test-ops",
    .flags = TACT_FEATURE_HOTPLUG | TACT_FEATURE_CONTACTS | TACT_FEATURE_TEXT |
             TACT_FEATURE_OUTPUT | TACT_FEATURE_FRAME_GROUPING |
             TACT_FEATURE_GAMEPAD | TACT_FEATURE_OUTPUT_LED |
             TACT_FEATURE_OUTPUT_RUMBLE | TACT_FEATURE_OUTPUT_REPORT,
    .start = custom_start,
    .stop = custom_stop,
    .wake = custom_wake,
    .wait = custom_wait,
    .output_scalar = custom_output_scalar,
    .rumble = custom_rumble,
    .output_report = custom_output_report,
};

static int failing_start(
    const tact_host *host, void **state, char *error, size_t error_cap) {
    (void)host;
    (void)state;
    snprintf(error, error_cap, "deliberate external failure");
    return -1;
}

static const tact_backend_ops failing_ops = {
    .abi_version = TACT_BACKEND_ABI_VERSION,
    .name = "failing-ops",
    .flags = TACT_FEATURE_HOTPLUG,
    .start = failing_start,
    .stop = custom_stop,
    .wake = custom_wake,
    .wait = custom_wait,
};

static int test_external_backend(void) {
    /* Invalid registration cases. */
    CHECK(tact_register_backend(NULL) == -1);
    const tact_backend_desc bad = { .name = "", .ops = &custom_ops };
    CHECK(tact_register_backend(&bad) == -1);
    const tact_backend_desc no_start = {
        .name = "broken", .ops = &(tact_backend_ops){
            .abi_version = TACT_BACKEND_ABI_VERSION,
        }
    };
    CHECK(tact_register_backend(&no_start) == -1);

    const tact_backend_desc desc = {
        .name = "external-pad",
        .auto_priority = 5000,
        .ops = &custom_ops,
    };
    CHECK(tact_register_backend(&desc) == 0);
    CHECK(tact_register_backend(&desc) == -1); /* duplicate */

    char error[256] = {0};
    tact_config config = tact_config_default();
    config.backend = TACT_BACKEND_CUSTOM;
    config.registered_name = "external-pad";
    config.error = error;
    config.error_capacity = sizeof error;
    tact *input = tact_open(&config);
    CHECK(input != NULL);
    if (!input) return failures != 0;
    const tact_capabilities *caps = tact_capabilities_get(input);
    CHECK(caps != NULL);
    if (caps) {
        CHECK(caps->backend == TACT_BACKEND_CUSTOM);
        CHECK(strcmp(caps->backend_name, "external-pad") == 0);
        CHECK(caps->unavailable_reason == NULL);
        CHECK((caps->flags & TACT_FEATURE_GAMEPAD) != 0);
        CHECK((caps->flags & TACT_FEATURE_OUTPUT_LED) != 0);
        CHECK((caps->flags & TACT_FEATURE_OUTPUT_RUMBLE) != 0);
        CHECK(caps->compiled_features & TACT_FEATURE_GAMEPAD);
        CHECK(strstr(caps->diagnostics, "custom startup note") != NULL);
    }
    CHECK(active_host != NULL);
    if (active_host) {
        active_host->append_diagnostic(active_host->user_data, "late note");
    }
    CHECK(caps && strstr(caps->diagnostics, "late note") == NULL);

    tact_device_list *devices = tact_load_devices(input);
    CHECK(devices != NULL && devices->count == 1);
    if (devices && devices->count == 1) {
        const tact_device_info *dev = &devices->items[0];
        CHECK(strcmp(dev->name, "External Test Pad") == 0);
        CHECK(dev->control_count == 1);
        CHECK(dev->output_count == 3);
        CHECK((tact_device_features_get(dev) & TACT_FEATURE_GAMEPAD) != 0);
        CHECK((tact_device_features_get(dev) & TACT_FEATURE_OUTPUT_LED) != 0);
        CHECK((tact_device_features_get(dev) &
               TACT_FEATURE_OUTPUT_RUMBLE) != 0);
        CHECK((tact_device_features_get(dev) &
               TACT_FEATURE_OUTPUT_REPORT) != 0);
        const tact_control_info *control =
            tact_find_control_by_role(dev, TACT_ROLE_GAMEPAD_SOUTH);
        CHECK(control != NULL && control->id == 1);
    }
    if (devices) tact_unload_devices(devices);

    CHECK(caps && (caps->flags & TACT_FEATURE_GAMEPAD) != 0);
    CHECK(caps && (caps->flags & TACT_FEATURE_OUTPUT_LED) != 0);
    CHECK(caps && (caps->flags & TACT_FEATURE_GESTURES) == 0);

    const uint32_t device_id = 1;
    CHECK(tact_set_output(input, device_id, 1, 200) == 0);
    CHECK(tact_rumble(input, device_id, 10, 20, 50) == 0);
    CHECK(tact_rumble(input, device_id, 10, 20, 999) == 0);
    const uint8_t report[2] = {0x11, 0x22};
    CHECK(tact_send_output_report(input, device_id, 3, report, 2) == 0);
    CHECK(tact_send_output_report(input, device_id, 3, report, 1) == -1);

    tact_statistics stats;
    for (int i = 0; i < 200; ++i) {
        CHECK(tact_statistics_get(input, &stats) == 0);
        if (stats.output_attempts >= 4) break;
        sleep_ms(5);
    }
    CHECK(tact_statistics_get(input, &stats) == 0);
    CHECK(stats.output_attempts == 4);
    CHECK(stats.output_failures == 1);
    CHECK(stats.last_output_error == -7);
    tact_close(input);

    /* An explicit failing registered backend returns NULL with a diagnosis. */
    const tact_backend_desc fail_desc = {
        .name = "external-fail",
        .auto_priority = 0,
        .ops = &failing_ops,
    };
    CHECK(tact_register_backend(&fail_desc) == 0);
    error[0] = '\0';
    config.registered_name = "external-fail";
    CHECK(tact_open(&config) == NULL);
    CHECK(strstr(error, "deliberate external failure") != NULL);
    config.registered_name = "missing-backend";
    CHECK(tact_open(&config) == NULL);
    config.registered_name = NULL;
    CHECK(tact_open(&config) == NULL);

    /* AUTO traverses registered priority entries and reports failed attempts. */
    const tact_backend_desc auto_fail = {
        .name = "auto-fail",
        .auto_priority = 6000,
        .ops = &failing_ops,
    };
    CHECK(tact_register_backend(&auto_fail) == 0);
    tact *automatic = tact_open(NULL);
    CHECK(automatic != NULL);
    if (automatic) {
        const tact_capabilities *info = tact_capabilities_get(automatic);
        CHECK(info != NULL);
        if (info) {
            CHECK(info->requested == TACT_BACKEND_AUTO);
            CHECK(info->fallback_attempts >= 1);
            CHECK(strstr(info->diagnostics, "auto-fail") != NULL);
            CHECK(strstr(info->diagnostics,
                         "deliberate external failure") != NULL);
            /* The higher-priority custom backend succeeds after auto-fail. */
            CHECK(info->backend == TACT_BACKEND_CUSTOM);
            CHECK(strcmp(info->backend_name, "external-pad") == 0);
        }
        tact_close(automatic);
    }

    /* Existing handles remain valid after unregistering the name. */
    config.registered_name = "external-pad";
    tact *old = tact_open(&config);
    CHECK(old != NULL);
    CHECK(tact_unregister_backend("external-pad") == 0);
    if (old) {
        const tact_capabilities *old_caps = tact_capabilities_get(old);
        CHECK(old_caps && strcmp(old_caps->backend_name, "external-pad") == 0);
        CHECK(tact_open(&config) == NULL);
        tact_close(old);
    }
    CHECK(tact_unregister_backend("auto-fail") == 0);
    CHECK(tact_unregister_backend("external-fail") == 0);
    CHECK(tact_unregister_backend("nonexistent") == -1);
    return failures != 0;
}

int main(void) {
    return test_external_backend();
}
