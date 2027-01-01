/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Deterministic test backend for tests. The test thread enqueues commands into
 * a mutex-protected dynamic queue; the input thread executes them through the
 * normal core path. Synchronous commands and barriers wait until prior work
 * and capture transitions have been handled.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tactus_internal.h"
#include "tactus_backend_util.h"
#include "tactus_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <pthread.h>
#include <time.h>
#endif

typedef enum test_cmd_kind {
    TEST_CMD_FRAME = 1,
    TEST_CMD_ADD = 2,
    TEST_CMD_REMOVE = 3,
    TEST_CMD_SET_RESYNC = 4,
    TEST_CMD_BARRIER = 5,
    TEST_CMD_CONTACT = 6,
    TEST_CMD_GESTURE = 7,
    TEST_CMD_TEXT = 8
} test_cmd_kind;

typedef struct test_result {
    int status;
    uint32_t device_id;
} test_result;

typedef struct test_add_payload {
    tactus_device_desc desc;
    tactus_control_desc *controls;
    tactus_output_desc *outputs;
} test_add_payload;

typedef struct test_command {
    struct test_command *next;
    test_cmd_kind kind;
    uint64_t seq;
    test_result *result;
    union {
        struct {
            uint32_t device_id;
            tact_event_time time;
            uint32_t frame;
            tactus_frame_entry *entries;
            size_t count;
        } frame;
        test_add_payload add;
        struct {
            uint32_t device_id;
        } remove;
        struct {
            uint32_t device_id;
            tactus_frame_entry *entries;
            size_t count;
        } resync;
        struct {
            uint32_t device_id;
            tact_event_time time;
            tact_contact_event contact;
        } contact;
        struct {
            uint32_t device_id;
            tact_event_time time;
            tact_gesture_event gesture;
        } gesture;
        struct {
            uint32_t device_id;
            tact_event_time time;
            uint32_t codepoint;
        } text;
    } as;
} test_command;

typedef struct test_known_device {
    uint32_t id;
    tactus_device_token *token;
    tactus_frame_entry *resync;
    size_t resync_count;
} test_known_device;

typedef struct test_state {
    const tact_host *host;
#ifdef _WIN32
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE cond;
#else
    pthread_mutex_t lock;
    pthread_cond_t cond;
#endif
    test_command *queue_head;
    test_command *queue_tail;
    int wake_pending;
    int paused;
    uint64_t next_seq;
    uint64_t processed_seq;
    test_known_device *devices;
    size_t device_count;
    size_t device_capacity;
    uint32_t output_count;
    uint32_t last_output_device;
    uint32_t last_output_id;
    int32_t last_output_value;
    int32_t last_output_high;
    uint32_t last_output_duration;
    size_t last_report_size;
} test_state;

static void test_lock(test_state *st) {
#ifdef _WIN32
    EnterCriticalSection(&st->lock);
#else
    pthread_mutex_lock(&st->lock);
#endif
}

static void test_unlock(test_state *st) {
#ifdef _WIN32
    LeaveCriticalSection(&st->lock);
#else
    pthread_mutex_unlock(&st->lock);
#endif
}

static void test_signal(test_state *st) {
#ifdef _WIN32
    WakeAllConditionVariable(&st->cond);
#else
    pthread_cond_broadcast(&st->cond);
#endif
}

static void test_wait_cond(test_state *st) {
#ifdef _WIN32
    SleepConditionVariableCS(&st->cond, &st->lock, INFINITE);
#else
    pthread_cond_wait(&st->cond, &st->lock);
#endif
}

typedef struct test_deadline {
    int finite;
#ifdef _WIN32
    ULONGLONG at;
#else
    struct timespec at;
#endif
} test_deadline;

static void test_deadline_init(test_deadline *deadline, int timeout_ms) {
    deadline->finite = timeout_ms >= 0;
    if (!deadline->finite) return;
#ifdef _WIN32
    deadline->at = GetTickCount64() + (ULONGLONG)timeout_ms;
#else
    clock_gettime(CLOCK_REALTIME, &deadline->at);
    deadline->at.tv_sec += (time_t)(timeout_ms / 1000);
    deadline->at.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline->at.tv_nsec >= 1000000000L) {
        deadline->at.tv_sec += 1;
        deadline->at.tv_nsec -= 1000000000L;
    }
#endif
}

static int test_wait_cond_until(
    test_state *st, const test_deadline *deadline) {
    if (!deadline->finite) {
        test_wait_cond(st);
        return 0;
    }
#ifdef _WIN32
    const ULONGLONG now = GetTickCount64();
    if (now >= deadline->at) return -1;
    const ULONGLONG remaining = deadline->at - now;
    const DWORD ms = remaining > 0x7fffffffu
        ? 0x7fffffffu : (DWORD)remaining;
    return SleepConditionVariableCS(&st->cond, &st->lock, ms) ? 0 : -1;
#else
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    if (now.tv_sec > deadline->at.tv_sec ||
        (now.tv_sec == deadline->at.tv_sec &&
         now.tv_nsec >= deadline->at.tv_nsec)) {
        return -1;
    }
    const int rc = pthread_cond_timedwait(
        &st->cond, &st->lock, &deadline->at);
    return rc == 0 ? 0 : -1;
#endif
}

static char *test_dup(const char *text) {
    if (!text) return NULL;
    const size_t length = strlen(text) + 1;
    char *copy = (char *)malloc(length);
    if (copy) memcpy(copy, text, length);
    return copy;
}

static void free_add_payload(test_add_payload *add) {
    if (!add) return;
    if (add->controls) {
        for (uint32_t i = 0; i < add->desc.control_count; ++i) {
            free((void *)add->controls[i].name);
            free((void *)add->controls[i].unit);
        }
        free(add->controls);
    }
    if (add->outputs) {
        for (uint32_t i = 0; i < add->desc.output_count; ++i) {
            free((void *)add->outputs[i].name);
        }
        free(add->outputs);
    }
    free((void *)add->desc.name);
    add->controls = NULL;
    add->outputs = NULL;
    add->desc.controls = NULL;
    add->desc.outputs = NULL;
    add->desc.name = NULL;
    add->desc.control_count = 0;
    add->desc.output_count = 0;
}

static int copy_add_payload(
    test_add_payload *out, const tactus_device_desc *desc) {
    memset(out, 0, sizeof(*out));
    if (!desc) return -1;
    if (desc->control_count > 0 && !desc->controls) return -1;

    out->desc.class_flags = desc->class_flags;
    out->desc.vendor_id = desc->vendor_id;
    out->desc.product_id = desc->product_id;
    out->desc.bus = desc->bus;
    out->desc.control_count = desc->control_count;
    out->desc.max_contacts = desc->max_contacts;
    out->desc.output_count = desc->output_count;
    out->desc.name = test_dup(desc->name);
    if (desc->name && !out->desc.name) goto fail;

    if (desc->control_count > 0) {
        out->controls = (tactus_control_desc *)calloc(
            desc->control_count, sizeof(*out->controls));
        if (!out->controls) goto fail;
        out->desc.controls = out->controls;
        for (uint32_t i = 0; i < desc->control_count; ++i) {
            out->controls[i] = desc->controls[i];
            out->controls[i].name = test_dup(desc->controls[i].name);
            out->controls[i].unit = test_dup(desc->controls[i].unit);
            if ((desc->controls[i].name && !out->controls[i].name) ||
                (desc->controls[i].unit && !out->controls[i].unit)) {
                goto fail;
            }
        }
    }
    if (desc->output_count > 0) {
        if (!desc->outputs) goto fail;
        out->outputs = (tactus_output_desc *)calloc(
            desc->output_count, sizeof(*out->outputs));
        if (!out->outputs) goto fail;
        out->desc.outputs = out->outputs;
        for (uint32_t i = 0; i < desc->output_count; ++i) {
            out->outputs[i] = desc->outputs[i];
            out->outputs[i].name = test_dup(desc->outputs[i].name);
            if (desc->outputs[i].name && !out->outputs[i].name) goto fail;
        }
    }
    return 0;

fail:
    free_add_payload(out);
    return -1;
}

static void free_test_command(test_command *cmd) {
    if (!cmd) return;
    switch (cmd->kind) {
        case TEST_CMD_FRAME:
            free(cmd->as.frame.entries);
            break;
        case TEST_CMD_ADD:
            free_add_payload(&cmd->as.add);
            break;
        case TEST_CMD_SET_RESYNC:
            free(cmd->as.resync.entries);
            break;
        default:
            break;
    }
    free(cmd);
}

static void test_queue_append(test_state *st, test_command *cmd) {
    cmd->next = NULL;
    if (st->queue_tail) {
        st->queue_tail->next = cmd;
    } else {
        st->queue_head = cmd;
    }
    st->queue_tail = cmd;
    cmd->seq = ++st->next_seq;
}

static int test_enqueue(test_state *st, test_command *cmd, uint64_t *seq_out) {
    test_lock(st);
    test_queue_append(st, cmd);
    if (seq_out) *seq_out = cmd->seq;
    test_signal(st);
    test_unlock(st);
    return 0;
}

static test_state *test_state_for(tact *input) {
    return (test_state *)tactus_core_backend_state(input, &tactus_test_ops);
}

static test_known_device *test_find_device(test_state *st, uint32_t id) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i].id == id) return &st->devices[i];
    }
    return NULL;
}

static void test_remove_known_at(test_state *st, size_t index) {
    free(st->devices[index].resync);
    for (size_t i = index + 1; i < st->device_count; ++i) {
        st->devices[i - 1] = st->devices[i];
    }
    st->device_count--;
}

static int test_known_add(
    test_state *st, uint32_t id, tactus_device_token *token) {
    if (st->device_count == st->device_capacity) {
        const size_t next =
            st->device_capacity ? st->device_capacity * 2 : 8;
        test_known_device *grown = (test_known_device *)realloc(
            st->devices, next * sizeof(*grown));
        if (!grown) return -1;
        st->devices = grown;
        st->device_capacity = next;
    }
    test_known_device *known = &st->devices[st->device_count++];
    memset(known, 0, sizeof(*known));
    known->id = id;
    known->token = token;
    return 0;
}

static int test_start(
    const tact_host *host, void **state, char *err, size_t err_cap) {
    test_state *st = (test_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "test backend allocation failed");
        return -1;
    }
#ifdef _WIN32
    InitializeCriticalSection(&st->lock);
    InitializeConditionVariable(&st->cond);
#else
    pthread_mutex_init(&st->lock, NULL);
    pthread_cond_init(&st->cond, NULL);
#endif
    st->host = host;
    *state = st;
    return 0;
}

static void test_stop(void *state) {
    test_state *st = (test_state *)state;
    if (!st) return;

    test_command *cmd = st->queue_head;
    while (cmd) {
        test_command *next = cmd->next;
        free_test_command(cmd);
        cmd = next;
    }
    st->queue_head = NULL;
    st->queue_tail = NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        free(st->devices[i].resync);
    }
    free(st->devices);

#ifdef _WIN32
    DeleteCriticalSection(&st->lock);
#else
    pthread_cond_destroy(&st->cond);
    pthread_mutex_destroy(&st->lock);
#endif
    free(st);
}

static void test_wake(void *state) {
    test_state *st = (test_state *)state;
    if (!st) return;
    test_lock(st);
    st->wake_pending = 1;
    test_signal(st);
    test_unlock(st);
}

/* Drop queued stale reports on capture entry. Topology/setup commands and
 * barriers stay so callers can continue to synchronize. */
static void test_flush(void *state) {
    test_state *st = (test_state *)state;
    if (!st) return;
    test_lock(st);
    test_command *prev = NULL;
    test_command *cmd = st->queue_head;
    while (cmd) {
        test_command *next = cmd->next;
        if (cmd->kind == TEST_CMD_FRAME ||
            cmd->kind == TEST_CMD_CONTACT ||
            cmd->kind == TEST_CMD_GESTURE ||
            cmd->kind == TEST_CMD_TEXT) {
            if (prev) {
                prev->next = next;
            } else {
                st->queue_head = next;
            }
            if (st->queue_tail == cmd) st->queue_tail = prev;
            free_test_command(cmd);
            cmd = next;
            continue;
        }
        prev = cmd;
        cmd = next;
    }
    test_unlock(st);
}

static tact_event_time test_legacy_time(uint64_t timestamp_ns) {
    tact_event_time time;
    memset(&time, 0, sizeof(time));
    time.event_ns = timestamp_ns;
    time.receipt_ns = timestamp_ns;
    time.source = TACT_TIMESTAMP_RECEIPT;
    return time;
}

static tactus_submit_time test_submit_time(const tact_event_time *time) {
    tactus_submit_time out;
    out.event_ns = time->event_ns;
    out.receipt_ns = time->receipt_ns;
    out.source = time->source;
    out.resolution_ns = time->resolution_ns;
    return out;
}

static void test_process_command(
    const tact_host *host, test_state *st, test_command *cmd) {
    switch (cmd->kind) {
        case TEST_CMD_ADD: {
            tactus_device_token *token = tactus_backend_register_device(
                host, &cmd->as.add.desc);
            int status = -1;
            uint32_t id = 0;
            if (token) {
                id = tactus_backend_device_id(host, token);
                if (test_known_add(st, id, token) == 0) {
                    status = 0;
                } else {
                    tactus_backend_unregister_device(host, token);
                    id = 0;
                }
            }
            if (cmd->result) {
                cmd->result->status = status;
                cmd->result->device_id = id;
            }
            break;
        }
        case TEST_CMD_REMOVE: {
            int status = -1;
            test_known_device *known =
                test_find_device(st, cmd->as.remove.device_id);
            if (known) {
                const size_t index = (size_t)(known - st->devices);
                tactus_device_token *token = known->token;
                if (tactus_backend_unregister_device(host, token) == 0) {
                    test_remove_known_at(st, index);
                    status = 0;
                }
            }
            if (cmd->result) cmd->result->status = status;
            break;
        }
        case TEST_CMD_FRAME: {
            test_known_device *known =
                test_find_device(st, cmd->as.frame.device_id);
            if (known) {
                const tactus_submit_time time =
                    test_submit_time(&cmd->as.frame.time);
                tactus_backend_submit_frame_timed(
                    host, known->token, &time,
                    cmd->as.frame.frame,
                    cmd->as.frame.entries,
                    cmd->as.frame.count);
            }
            break;
        }
        case TEST_CMD_CONTACT: {
            test_known_device *known =
                test_find_device(st, cmd->as.contact.device_id);
            if (known) {
                const tactus_submit_time time =
                    test_submit_time(&cmd->as.contact.time);
                tactus_backend_submit_contact_timed(
                    host, known->token, &time, 0,
                    &cmd->as.contact.contact);
            }
            break;
        }
        case TEST_CMD_GESTURE: {
            test_known_device *known =
                test_find_device(st, cmd->as.gesture.device_id);
            if (known) {
                const tactus_submit_time time =
                    test_submit_time(&cmd->as.gesture.time);
                tactus_backend_submit_gesture_timed(
                    host, known->token, &time, 0,
                    &cmd->as.gesture.gesture);
            }
            break;
        }
        case TEST_CMD_TEXT: {
            test_known_device *known =
                test_find_device(st, cmd->as.text.device_id);
            if (known) {
                const tactus_submit_time time =
                    test_submit_time(&cmd->as.text.time);
                tactus_backend_submit_text_timed(
                    host, known->token, &time, 0,
                    cmd->as.text.codepoint);
            }
            break;
        }
        case TEST_CMD_SET_RESYNC: {
            int status = -1;
            test_known_device *known =
                test_find_device(st, cmd->as.resync.device_id);
            if (known) {
                free(known->resync);
                known->resync = cmd->as.resync.entries;
                known->resync_count = cmd->as.resync.count;
                cmd->as.resync.entries = NULL;
                cmd->as.resync.count = 0;
                status = 0;
            }
            if (cmd->result) cmd->result->status = status;
            break;
        }
        case TEST_CMD_BARRIER:
            break;
    }
}

static void test_wait(void *state, int timeout_ms) {
    test_state *st = (test_state *)state;
    if (!st) return;

    test_deadline deadline;
    test_deadline_init(&deadline, timeout_ms);
    test_lock(st);
    for (;;) {
        if (tactus_backend_stopping(st->host) ||
            st->wake_pending || (!st->paused && st->queue_head)) {
            break;
        }
        if (timeout_ms == 0) break;
        if (test_wait_cond_until(st, &deadline) != 0) break;
    }

    if (tactus_backend_stopping(st->host)) {
        test_unlock(st);
        return;
    }
    if (st->wake_pending) {
        st->wake_pending = 0;
        test_unlock(st);
        return;
    }
    if (st->paused || !st->queue_head) {
        test_unlock(st);
        return;
    }

    for (;;) {
        while (st->paused &&
               !tactus_backend_stopping(st->host)) {
            if (timeout_ms == 0 ||
                test_wait_cond_until(st, &deadline) != 0) {
                test_unlock(st);
                return;
            }
        }
        if (tactus_backend_stopping(st->host)) break;
        if (st->wake_pending) break;
        test_command *cmd = st->queue_head;
        if (!cmd) break;
        st->queue_head = cmd->next;
        if (!st->queue_head) st->queue_tail = NULL;
        test_unlock(st);

        test_process_command(st->host, st, cmd);

        test_lock(st);
        if (cmd->seq > st->processed_seq) st->processed_seq = cmd->seq;
        test_signal(st);
        free_test_command(cmd);
    }
    test_unlock(st);
}

/* Runs on the input thread at capture entry. */
static void test_sync_state(void *state) {
    test_state *st = (test_state *)state;
    if (!st) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        test_known_device *known = &st->devices[i];
        if (known->token && known->resync && known->resync_count > 0) {
            tactus_backend_submit_frame(
                st->host,
                known->token,
                0,
                0,
                known->resync,
                known->resync_count);
        }
    }
}

static int test_output_scalar(
    void *state, uint32_t device_id, uint32_t output_id, int32_t value) {
    test_state *st = (test_state *)state;
    if (!st) return -1;
    test_lock(st);
    st->output_count++;
    st->last_output_device = device_id;
    st->last_output_id = output_id;
    st->last_output_value = value;
    st->last_output_high = 0;
    st->last_output_duration = 0;
    st->last_report_size = 0;
    test_unlock(st);
    return 0;
}

static int test_rumble(
    void *state, uint32_t device_id, int32_t low, int32_t high,
    uint32_t duration_ms) {
    test_state *st = (test_state *)state;
    if (!st) return -1;
    test_lock(st);
    st->output_count++;
    st->last_output_device = device_id;
    st->last_output_id = 0;
    st->last_output_value = low;
    st->last_output_high = high;
    st->last_output_duration = duration_ms;
    st->last_report_size = 0;
    test_unlock(st);
    return 0;
}

static int test_output_report(
    void *state, uint32_t device_id, uint32_t output_id,
    const uint8_t *data, size_t size) {
    test_state *st = (test_state *)state;
    if (!st || !data) return -1;
    test_lock(st);
    st->output_count++;
    st->last_output_device = device_id;
    st->last_output_id = output_id;
    st->last_output_value = 0;
    st->last_output_high = 0;
    st->last_output_duration = 0;
    st->last_report_size = size;
    test_unlock(st);
    return 0;
}

const tact_backend_ops tactus_test_ops = {
    .abi_version = TACT_BACKEND_ABI_VERSION,
    .name = "test",
    .flags = TACT_FEATURE_HOTPLUG | TACT_FEATURE_STATE_QUERY |
        TACT_FEATURE_CONTACTS | TACT_FEATURE_GESTURES | TACT_FEATURE_TEXT |
        TACT_FEATURE_OUTPUT | TACT_FEATURE_FRAME_GROUPING |
        TACT_FEATURE_GAMEPAD | TACT_FEATURE_ACTIVE_LAYOUT_TEXT |
        TACT_FEATURE_OUTPUT_LED | TACT_FEATURE_OUTPUT_RUMBLE |
        TACT_FEATURE_OUTPUT_REPORT,
    .start = test_start,
    .stop = test_stop,
    .wake = test_wake,
    .flush = test_flush,
    .sync_state = test_sync_state,
    .wait = test_wait,
    .output_scalar = test_output_scalar,
    .rumble = test_rumble,
    .output_report = test_output_report,
};

static int test_wait_seq(
    tact *input, test_state *st, uint64_t seq, int timeout_ms) {
    if (tactus_core_is_caller_driven(input)) {
        const uint64_t start = tact_now_ns();
        for (;;) {
            if (tactus_core_service(input, 0) != 0) return -1;
            test_lock(st);
            const int done = st->processed_seq >= seq;
            test_unlock(st);
            if (done) return 0;
            if (timeout_ms == 0) return -1;
            if (timeout_ms > 0 &&
                tact_now_ns() - start >= (uint64_t)timeout_ms * 1000000u) {
                return -1;
            }
        }
    }
    test_lock(st);
    int failed = 0;
    test_deadline deadline;
    test_deadline_init(&deadline, timeout_ms);
    while (st->processed_seq < seq) {
        if (test_wait_cond_until(st, &deadline) != 0) {
            failed = 1;
            break;
        }
    }
    test_unlock(st);
    return failed ? -1 : 0;
}

int tact_test_add_device(
    tact *input, const tactus_device_desc *desc, uint32_t *device_id) {
    test_state *st = test_state_for(input);
    if (!st || !desc) return -1;

    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_ADD;
    if (copy_add_payload(&cmd->as.add, desc) != 0) {
        free(cmd);
        return -1;
    }
    test_result result = { .status = -1, .device_id = 0 };
    cmd->result = &result;
    uint64_t seq = 0;
    test_enqueue(st, cmd, &seq);
    if (test_wait_seq(input, st, seq, -1) != 0) return -1;
    if (device_id) *device_id = result.device_id;
    return result.status;
}

int tact_test_remove_device(tact *input, uint32_t device_id) {
    test_state *st = test_state_for(input);
    if (!st || device_id == 0) return -1;

    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_REMOVE;
    cmd->as.remove.device_id = device_id;
    test_result result = { .status = -1, .device_id = 0 };
    cmd->result = &result;
    uint64_t seq = 0;
    test_enqueue(st, cmd, &seq);
    if (test_wait_seq(input, st, seq, -1) != 0) return -1;
    return result.status;
}

int tact_test_submit_frame(
    tact *input,
    uint32_t device_id,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_frame_entry *entries,
    size_t count) {
    test_state *st = test_state_for(input);
    if (!st || device_id == 0) return -1;
    if (count > 0 && !entries) return -1;

    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_FRAME;
    cmd->as.frame.device_id = device_id;
    cmd->as.frame.time = test_legacy_time(timestamp_ns);
    cmd->as.frame.frame = frame;
    cmd->as.frame.count = count;
    if (count > 0) {
        cmd->as.frame.entries = (tactus_frame_entry *)malloc(
            count * sizeof(*cmd->as.frame.entries));
        if (!cmd->as.frame.entries) {
            free(cmd);
            return -1;
        }
        memcpy(
            cmd->as.frame.entries, entries,
            count * sizeof(*cmd->as.frame.entries));
    }
    test_enqueue(st, cmd, NULL);
    return 0;
}

int tact_test_submit_frame_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    uint32_t frame, const tactus_frame_entry *entries, size_t count) {
    test_state *st = test_state_for(input);
    if (!st || device_id == 0 || !time) return -1;
    if (count > 0 && !entries) return -1;

    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_FRAME;
    cmd->as.frame.device_id = device_id;
    cmd->as.frame.time = *time;
    cmd->as.frame.frame = frame;
    cmd->as.frame.count = count;
    if (count > 0) {
        cmd->as.frame.entries = (tactus_frame_entry *)malloc(
            count * sizeof(*cmd->as.frame.entries));
        if (!cmd->as.frame.entries) {
            free(cmd);
            return -1;
        }
        memcpy(
            cmd->as.frame.entries, entries,
            count * sizeof(*cmd->as.frame.entries));
    }
    test_enqueue(st, cmd, NULL);
    return 0;
}

int tact_test_set_resync(
    tact *input,
    uint32_t device_id,
    const tactus_frame_entry *entries,
    size_t count) {
    test_state *st = test_state_for(input);
    if (!st || device_id == 0) return -1;
    if (count > 0 && !entries) return -1;

    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_SET_RESYNC;
    cmd->as.resync.device_id = device_id;
    cmd->as.resync.count = count;
    if (count > 0) {
        cmd->as.resync.entries = (tactus_frame_entry *)malloc(
            count * sizeof(*cmd->as.resync.entries));
        if (!cmd->as.resync.entries) {
            free(cmd);
            return -1;
        }
        memcpy(
            cmd->as.resync.entries, entries,
            count * sizeof(*cmd->as.resync.entries));
        for (size_t i = 0; i < count; ++i) {
            cmd->as.resync.entries[i].flags |= TACT_EVENT_FLAG_RESYNC;
        }
    }
    test_result result = { .status = -1, .device_id = 0 };
    cmd->result = &result;
    uint64_t seq = 0;
    test_enqueue(st, cmd, &seq);
    if (test_wait_seq(input, st, seq, -1) != 0) return -1;
    return result.status;
}

int tact_test_barrier(tact *input, int timeout_ms) {
    test_state *st = test_state_for(input);
    if (!st) return -1;

    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_BARRIER;
    uint64_t seq = 0;
    test_enqueue(st, cmd, &seq);
    return test_wait_seq(input, st, seq, timeout_ms);
}

void tact_test_pause(tact *input) {
    test_state *st = test_state_for(input);
    if (!st) return;
    test_lock(st);
    st->paused = 1;
    test_unlock(st);
}

void tact_test_resume(tact *input) {
    test_state *st = test_state_for(input);
    if (!st) return;
    test_lock(st);
    st->paused = 0;
    test_signal(st);
    test_unlock(st);
}


int tact_test_submit_contact(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    const tact_contact_event *contact) {
    if (!contact) return -1;
    test_state *st = test_state_for(input);
    if (!st || device_id == 0) return -1;
    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_CONTACT;
    cmd->as.contact.device_id = device_id;
    cmd->as.contact.time = test_legacy_time(timestamp_ns);
    cmd->as.contact.contact = *contact;
    test_enqueue(st, cmd, NULL);
    return 0;
}

int tact_test_submit_gesture(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    const tact_gesture_event *gesture) {
    if (!gesture) return -1;
    test_state *st = test_state_for(input);
    if (!st || device_id == 0) return -1;
    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_GESTURE;
    cmd->as.gesture.device_id = device_id;
    cmd->as.gesture.time = test_legacy_time(timestamp_ns);
    cmd->as.gesture.gesture = *gesture;
    test_enqueue(st, cmd, NULL);
    return 0;
}

int tact_test_submit_text(
    tact *input, uint32_t device_id, uint64_t timestamp_ns,
    uint32_t codepoint) {
    test_state *st = test_state_for(input);
    if (!st || device_id == 0) return -1;
    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_TEXT;
    cmd->as.text.device_id = device_id;
    cmd->as.text.time = test_legacy_time(timestamp_ns);
    cmd->as.text.codepoint = codepoint;
    test_enqueue(st, cmd, NULL);
    return 0;
}

int tact_test_submit_contact_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    const tact_contact_event *contact) {
    if (!contact) return -1;
    test_state *st = test_state_for(input);
    if (!st || device_id == 0 || !time) return -1;
    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_CONTACT;
    cmd->as.contact.device_id = device_id;
    cmd->as.contact.time = *time;
    cmd->as.contact.contact = *contact;
    test_enqueue(st, cmd, NULL);
    return 0;
}

int tact_test_submit_gesture_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    const tact_gesture_event *gesture) {
    if (!gesture) return -1;
    test_state *st = test_state_for(input);
    if (!st || device_id == 0 || !time) return -1;
    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_GESTURE;
    cmd->as.gesture.device_id = device_id;
    cmd->as.gesture.time = *time;
    cmd->as.gesture.gesture = *gesture;
    test_enqueue(st, cmd, NULL);
    return 0;
}

int tact_test_submit_text_timed(
    tact *input, uint32_t device_id, const tact_event_time *time,
    uint32_t codepoint) {
    test_state *st = test_state_for(input);
    if (!st || device_id == 0 || !time) return -1;
    test_command *cmd = (test_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TEST_CMD_TEXT;
    cmd->as.text.device_id = device_id;
    cmd->as.text.time = *time;
    cmd->as.text.codepoint = codepoint;
    test_enqueue(st, cmd, NULL);
    return 0;
}

uint32_t tact_test_output_count(tact *input) {
    test_state *st = test_state_for(input);
    if (!st) return 0;
    test_lock(st);
    const uint32_t count = st->output_count;
    test_unlock(st);
    return count;
}

int tact_test_last_output(
    tact *input, uint32_t *device_id, uint32_t *output_id,
    int32_t *value, int32_t *high, uint32_t *duration_ms,
    size_t *report_size) {
    test_state *st = test_state_for(input);
    if (!st) return -1;
    test_lock(st);
    if (st->output_count == 0) {
        test_unlock(st);
        return -1;
    }
    if (device_id) *device_id = st->last_output_device;
    if (output_id) *output_id = st->last_output_id;
    if (value) *value = st->last_output_value;
    if (high) *high = st->last_output_high;
    if (duration_ms) *duration_ms = st->last_output_duration;
    if (report_size) *report_size = st->last_report_size;
    test_unlock(st);
    return 0;
}
