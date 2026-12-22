/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Deterministic fake backend for Tactus tests. Events are injected from the
 * test thread into a mutex-protected queue, then normalized/submitted by the
 * real input thread. Barriers verify that pending capture/focus transitions
 * and earlier events have been handled.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tactus_internal.h"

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

#define FAKE_QUEUE_CAPACITY (TACTUS_RING_CAPACITY * 2u)

typedef struct fake_command {
    tactus_event event;
    int barrier;
} fake_command;

typedef struct fake_state {
#ifdef _WIN32
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE cond;
#else
    pthread_mutex_t lock;
    pthread_cond_t cond;
#endif
    fake_command queue[FAKE_QUEUE_CAPACITY];
    size_t head;
    size_t count;
    int wake_pending;
    uint64_t enqueued_barriers;
    uint64_t processed_barriers;
    tactus *core;
} fake_state;

static void fake_lock(fake_state *st) {
#ifdef _WIN32
    EnterCriticalSection(&st->lock);
#else
    pthread_mutex_lock(&st->lock);
#endif
}

static void fake_unlock(fake_state *st) {
#ifdef _WIN32
    LeaveCriticalSection(&st->lock);
#else
    pthread_mutex_unlock(&st->lock);
#endif
}

static void fake_signal(fake_state *st) {
#ifdef _WIN32
    WakeAllConditionVariable(&st->cond);
#else
    pthread_cond_broadcast(&st->cond);
#endif
}

static void fake_wait_cond(fake_state *st) {
#ifdef _WIN32
    SleepConditionVariableCS(&st->cond, &st->lock, INFINITE);
#else
    pthread_cond_wait(&st->cond, &st->lock);
#endif
}

static int fake_wait_cond_timeout(fake_state *st, uint32_t timeout_ms) {
#ifdef _WIN32
    return SleepConditionVariableCS(&st->cond, &st->lock, timeout_ms) ? 0 : -1;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(timeout_ms / 1000u);
    ts.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    int rc = pthread_cond_timedwait(&st->cond, &st->lock, &ts);
    return rc == 0 ? 0 : -1;
#endif
}

static int fake_enqueue(fake_state *st, const fake_command *cmd) {
    fake_lock(st);
    if (st->count >= FAKE_QUEUE_CAPACITY) {
        fake_unlock(st);
        return -1;
    }
    size_t index = (st->head + st->count) % FAKE_QUEUE_CAPACITY;
    st->queue[index] = *cmd;
    st->count++;
    fake_signal(st);
    fake_unlock(st);
    return 0;
}

static int fake_start(tactus *core, char *err, size_t err_cap) {
    fake_state *st = (fake_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "fake backend allocation failed");
        return -1;
    }
#ifdef _WIN32
    InitializeCriticalSection(&st->lock);
    InitializeConditionVariable(&st->cond);
#else
    pthread_mutex_init(&st->lock, NULL);
    pthread_cond_init(&st->cond, NULL);
#endif
    st->core = core;
    core->backend = st;
    return 0;
}

static void fake_stop(tactus *core) {
    fake_state *st = (fake_state *)core->backend;
    if (!st) return;
#ifdef _WIN32
    DeleteCriticalSection(&st->lock);
#else
    pthread_cond_destroy(&st->cond);
    pthread_mutex_destroy(&st->lock);
#endif
    free(st);
    core->backend = NULL;
}

static void fake_wake(tactus *core) {
    fake_state *st = (fake_state *)core->backend;
    if (!st) return;
    fake_lock(st);
    st->wake_pending = 1;
    fake_signal(st);
    fake_unlock(st);
}

/* Drop queued events when capture is entered, preserving barriers so a test's
 * post-transition barrier still completes after the flush. */
static void fake_flush(tactus *core) {
    fake_state *st = (fake_state *)core->backend;
    if (!st) return;
    fake_lock(st);
    size_t kept = 0;
    for (size_t i = 0; i < st->count; ++i) {
        size_t src = (st->head + i) % FAKE_QUEUE_CAPACITY;
        if (!st->queue[src].barrier) continue;
        size_t dst = (st->head + kept) % FAKE_QUEUE_CAPACITY;
        if (dst != src) st->queue[dst] = st->queue[src];
        kept++;
    }
    st->count = kept;
    fake_unlock(st);
}

static void fake_wait(tactus *core) {
    fake_state *st = (fake_state *)core->backend;
    if (!st) return;

    fake_lock(st);
    while (!atomic_load_explicit(&core->stop, memory_order_acquire) &&
           !st->wake_pending &&
           st->count == 0) {
        fake_wait_cond(st);
    }

    if (atomic_load_explicit(&core->stop, memory_order_acquire)) {
        fake_unlock(st);
        return;
    }
    if (st->wake_pending) {
        st->wake_pending = 0;
        fake_unlock(st);
        return;
    }

    for (;;) {
        if (atomic_load_explicit(&core->stop, memory_order_acquire)) break;
        /* A capture/focus change arrived while processing: return so the core
         * loop syncs transitions before any remaining queued event/barrier. */
        if (st->wake_pending) break;
        if (st->count == 0) break;

        fake_command cmd = st->queue[st->head];
        st->head = (st->head + 1u) % FAKE_QUEUE_CAPACITY;
        st->count--;
        fake_unlock(st);

        if (cmd.barrier) {
            fake_lock(st);
            st->processed_barriers++;
            fake_signal(st);
        } else {
            tactus_internal_submit(
                core,
                cmd.event.timestamp_ns,
                cmd.event.type,
                cmd.event.code,
                cmd.event.value,
                cmd.event.value_y);
            fake_lock(st);
        }
    }

    fake_unlock(st);
}

const tactus_backend_ops tactus_fake_ops = {
    .name = "fake",
    .flags = TACTUS_CAP_MOUSE | TACTUS_CAP_KEYBOARD | TACTUS_CAP_WHEEL | TACTUS_CAP_RAW_MOTION,
    .start = fake_start,
    .stop = fake_stop,
    .wake = fake_wake,
    .flush = fake_flush,
    .wait = fake_wait,
};

static fake_state *fake_state_for(tactus *input) {
    if (!input || input->ops != &tactus_fake_ops) return NULL;
    return (fake_state *)input->backend;
}

int tactus_fake_push(tactus *input, const tactus_event *event) {
    if (!event) return -1;
    if (event->type < TACTUS_EVENT_MOUSE_MOTION || event->type > TACTUS_EVENT_KEY) return -1;
    fake_state *st = fake_state_for(input);
    if (!st) return -1;
    fake_command cmd;
    cmd.event = *event;
    cmd.barrier = 0;
    return fake_enqueue(st, &cmd);
}

int tactus_fake_barrier(tactus *input, uint32_t timeout_ms) {
    fake_state *st = fake_state_for(input);
    if (!st) return -1;

    fake_lock(st);
    if (st->count >= FAKE_QUEUE_CAPACITY) {
        fake_unlock(st);
        return -1;
    }
    uint64_t target = ++st->enqueued_barriers;
    size_t index = (st->head + st->count) % FAKE_QUEUE_CAPACITY;
    memset(&st->queue[index], 0, sizeof(st->queue[index]));
    st->queue[index].barrier = 1;
    st->count++;
    fake_signal(st);

    int timed_out = 0;
    while (st->processed_barriers < target) {
        if (timeout_ms == 0) {
            fake_wait_cond(st);
        } else if (fake_wait_cond_timeout(st, timeout_ms) != 0) {
            timed_out = 1;
            break;
        }
    }
    fake_unlock(st);
    return timed_out ? -1 : 0;
}
