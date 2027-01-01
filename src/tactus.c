/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus core: public API, lock-free SPSC ring with reserve, input thread
 * lifecycle, monotonic clock, device registry/snapshots, capture gating, and
 * synthetic neutralization.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tactus_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <malloc.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <errno.h>
#include <mach/mach_time.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#else
#include <errno.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#endif

/* ------------------------------------------------------------------------- */
/* Monotonic clock                                                           */
/* ------------------------------------------------------------------------- */

#ifdef TACTUS_ENABLE_TEST_HOOKS
static _Atomic int test_clock_active;
static _Atomic uint64_t test_clock_ns;

void tactus_test_clock_set(uint64_t ns) {
    atomic_store_explicit(&test_clock_ns, ns, memory_order_release);
    atomic_store_explicit(&test_clock_active, 1, memory_order_release);
}

void tactus_test_clock_clear(void) {
    atomic_store_explicit(&test_clock_active, 0, memory_order_release);
}

static _Atomic uint32_t test_backend_fail_mask;

void tactus_test_fail_backend_start(tact_backend backend) {
    if ((int)backend <= (int)TACT_BACKEND_NONE ||
        (int)backend > (int)TACT_BACKEND_WAYLAND) {
        return;
    }
    atomic_fetch_or_explicit(
        &test_backend_fail_mask, 1u << (unsigned)backend,
        memory_order_release);
}

void tactus_test_clear_backend_failures(void) {
    atomic_store_explicit(&test_backend_fail_mask, 0, memory_order_release);
}
#endif

static void *default_alloc(void *user, size_t size) {
    (void)user;
    return malloc(size);
}

static void default_free(void *user, void *ptr) {
    (void)user;
    free(ptr);
}

uint64_t tact_now_ns(void) {
#ifdef TACTUS_ENABLE_TEST_HOOKS
    if (atomic_load_explicit(&test_clock_active, memory_order_acquire)) {
        return atomic_load_explicit(&test_clock_ns, memory_order_acquire);
    }
#endif
#ifdef _WIN32
    static _Atomic uint64_t qpc_freq;
    static _Atomic uint64_t qpc_mul;
    uint64_t f = atomic_load_explicit(&qpc_freq, memory_order_acquire);
    if (f == 0) {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        f = (uint64_t)freq.QuadPart;
        const uint64_t mul = (f != 0 && 1000000000ull % f == 0)
            ? 1000000000ull / f
            : 0;
        atomic_store_explicit(&qpc_mul, mul, memory_order_relaxed);
        atomic_store_explicit(&qpc_freq, f, memory_order_release);
    }
    if (f == 0) return 0;
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    const uint64_t c = (uint64_t)counter.QuadPart;
    const uint64_t mul = atomic_load_explicit(&qpc_mul, memory_order_relaxed);
    if (mul != 0) return c * mul;
    const uint64_t sec = c / f;
    const uint64_t rem = c % f;
    return sec * 1000000000ull + (rem * 1000000000ull) / f;
#elif defined(__APPLE__)
    static _Atomic uint64_t timebase_numer;
    static _Atomic uint64_t timebase_denom;
    uint64_t denom = atomic_load_explicit(&timebase_denom, memory_order_acquire);
    if (denom == 0) {
        mach_timebase_info_data_t info;
        if (mach_timebase_info(&info) != KERN_SUCCESS || info.denom == 0) {
            return 0;
        }
        atomic_store_explicit(
            &timebase_numer, (uint64_t)info.numer, memory_order_relaxed);
        atomic_store_explicit(
            &timebase_denom, (uint64_t)info.denom, memory_order_release);
        denom = (uint64_t)info.denom;
    }
    const uint64_t numer =
        atomic_load_explicit(&timebase_numer, memory_order_relaxed);
    const uint64_t ticks = (uint64_t)mach_absolute_time();
    if (numer == denom) return ticks;
    return (ticks / denom) * numer + ((ticks % denom) * numer) / denom;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static uint64_t core_now_ns(const tact *core) {
    if (core && core->hooks.clock_ns) {
        return core->hooks.clock_ns(core->hooks.user);
    }
    return tact_now_ns();
}

static void *core_alloc(const tact *core, size_t size) {
    return core->hooks.alloc(core->hooks.user, size);
}

static void *core_calloc(const tact *core, size_t count, size_t size) {
    if (size != 0 && count > SIZE_MAX / size) return NULL;
    const size_t total = count * size;
    void *memory = core_alloc(core, total);
    if (memory) memset(memory, 0, total);
    return memory;
}

static void core_free(const tact *core, void *ptr) {
    if (core && ptr) core->hooks.free(core->hooks.user, ptr);
}

/* ------------------------------------------------------------------------- */
/* Lock-free SPSC ring with critical reserve                                 */
/* ------------------------------------------------------------------------- */

/* Shared checked timestamp conversion helpers. */
int tactus_timestamp_from_usec(uint64_t usec, uint64_t *out_ns) {
    if (!out_ns || usec > UINT64_MAX / 1000ull) return 0;
    *out_ns = usec * 1000ull;
    return 1;
}

int tactus_timestamp_from_timespec(
    int64_t sec, int64_t usec, uint64_t *out_ns) {
    if (!out_ns || sec < 0 || usec < 0 || usec >= 1000000) return 0;
    const uint64_t s = (uint64_t)sec;
    const uint64_t u = (uint64_t)usec;
    if (s > UINT64_MAX / 1000000000ull) return 0;
    const uint64_t sec_ns = s * 1000000000ull;
    const uint64_t usec_ns = u * 1000ull;
    if (sec_ns > UINT64_MAX - usec_ns) return 0;
    *out_ns = sec_ns + usec_ns;
    return 1;
}

#if defined(__SIZEOF_INT128__)
__extension__ typedef unsigned __int128 tactus_uint128;
#endif

/* Exact floor(ticks * numer / denom), rejecting results above UINT64_MAX. */
int tactus_timestamp_from_ticks(
    uint64_t ticks, uint64_t numer, uint64_t denom, uint64_t *out_ns) {
    if (!out_ns || denom == 0 || numer == 0) return 0;
#if defined(__SIZEOF_INT128__)
    const tactus_uint128 product =
        (tactus_uint128)ticks * (tactus_uint128)numer;
    const tactus_uint128 quotient = product / (tactus_uint128)denom;
    if (quotient > (tactus_uint128)UINT64_MAX) return 0;
    *out_ns = (uint64_t)quotient;
    return 1;
#else
    const uint64_t a_lo = ticks & UINT64_C(0xFFFFFFFF);
    const uint64_t a_hi = ticks >> 32;
    const uint64_t b_lo = numer & UINT64_C(0xFFFFFFFF);
    const uint64_t b_hi = numer >> 32;
    const uint64_t p0 = a_lo * b_lo;
    const uint64_t p1 = a_lo * b_hi;
    const uint64_t p2 = a_hi * b_lo;
    const uint64_t p3 = a_hi * b_hi;
    const uint64_t mid = (p0 >> 32) + (p1 & UINT64_C(0xFFFFFFFF)) +
                         (p2 & UINT64_C(0xFFFFFFFF));
    const uint64_t lo = (mid << 32) | (p0 & UINT64_C(0xFFFFFFFF));
    const uint64_t hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
    if (hi >= denom) return 0;
    uint64_t rem = hi;
    uint64_t quotient = 0;
    for (int bit_index = 63; bit_index >= 0; --bit_index) {
        const uint64_t next_bit = (lo >> bit_index) & 1u;
        const uint64_t carry = rem >> 63;
        const uint64_t shifted = (rem << 1) | next_bit;
        quotient <<= 1;
        if (carry || shifted >= denom) {
            rem = shifted - denom;
            quotient |= 1u;
        } else {
            rem = shifted;
        }
    }
    *out_ns = quotient;
    return 1;
#endif
}

int tactus_ring_init_alloc(
    tactus_ring *ring, uint32_t capacity,
    tact_alloc_fn alloc, tact_free_fn free, void *alloc_user) {
    if (!ring || !alloc || !free) return -1;
    if (capacity == 0) capacity = TACTUS_RING_DEFAULT_CAPACITY;
    if (capacity < TACTUS_RING_MIN_CAPACITY ||
        capacity > TACTUS_RING_MAX_CAPACITY ||
        (capacity & (capacity - 1u)) != 0) {
        return -1;
    }
    memset(ring, 0, sizeof(*ring));
    ring->alloc = alloc;
    ring->free = free;
    ring->alloc_user = alloc_user;
    ring->slots = (tactus_ring_slot *)alloc(
        alloc_user, (size_t)capacity * sizeof(*ring->slots));
    if (!ring->slots) return -1;
    memset(ring->slots, 0, (size_t)capacity * sizeof(*ring->slots));
    ring->capacity = capacity;
    ring->mask = capacity - 1u;
    ring->reserve = capacity / 4u;
    ring->ordinary_limit = capacity - ring->reserve;
    atomic_init(&ring->head, 0);
    atomic_init(&ring->tail, 0);
    tactus_ring_stats *stats = &ring->stats;
    atomic_init(&stats->ordinary_dropped, 0);
    atomic_init(&stats->critical_dropped, 0);
    atomic_init(&stats->attempts, 0);
    atomic_init(&stats->enqueued, 0);
    atomic_init(&stats->high_water, 0);
    atomic_init(&stats->last_event_ns, 0);
    atomic_init(&stats->last_receipt_ns, 0);
    atomic_init(&stats->last_sequence, 0);
    atomic_init(&stats->last_source, TACT_TIMESTAMP_RECEIPT);
    atomic_init(&stats->last_resolution_ns, 0);
    for (size_t i = 0; i < sizeof(stats->source_counts) /
                              sizeof(stats->source_counts[0]); ++i) {
        atomic_init(&stats->source_counts[i], 0);
    }
    return 0;
}

int tactus_ring_init(tactus_ring *ring, uint32_t capacity) {
    return tactus_ring_init_alloc(
        ring, capacity, default_alloc, default_free, NULL);
}

void tactus_ring_destroy(tactus_ring *ring) {
    if (!ring) return;
    if (ring->slots && ring->free) {
        ring->free(ring->alloc_user, ring->slots);
    }
    ring->slots = NULL;
    ring->alloc = NULL;
    ring->free = NULL;
    ring->alloc_user = NULL;
    ring->capacity = 0;
}

static void ring_inc(_Atomic uint64_t *value) {
    const uint64_t old = atomic_load_explicit(value, memory_order_relaxed);
    atomic_store_explicit(value, old + 1, memory_order_relaxed);
}

int tactus_ring_push_timed(
    tactus_ring *ring, const tact_event *event,
    const tact_event_time *time, int critical) {
    if (!ring || !ring->slots || !event || !time) return 0;
    tactus_ring_stats *stats = &ring->stats;
    ring_inc(&stats->attempts);
    const uint64_t head =
        atomic_load_explicit(&ring->head, memory_order_relaxed);
    const uint64_t tail =
        atomic_load_explicit(&ring->tail, memory_order_acquire);
    const uint64_t limit =
        critical ? (uint64_t)ring->capacity : (uint64_t)ring->ordinary_limit;

    if (head - tail >= limit) {
        ring_inc(critical ? &stats->critical_dropped
                          : &stats->ordinary_dropped);
        return 0;
    }

    const uint64_t sequence = head + 1;
    tactus_ring_slot *slot = &ring->slots[head & ring->mask];
    slot->event = *event;
    slot->event.timestamp_ns = time->event_ns;
    slot->time = *time;
    slot->time.event_ns = time->event_ns;
    slot->time.sequence = sequence;
    atomic_store_explicit(&slot->stamp, sequence, memory_order_release);
    atomic_store_explicit(&ring->head, sequence, memory_order_release);

    ring_inc(&stats->enqueued);
    const uint64_t occupancy = sequence - tail;
    const uint64_t high_water =
        atomic_load_explicit(&stats->high_water, memory_order_relaxed);
    if (occupancy > high_water) {
        atomic_store_explicit(&stats->high_water, occupancy,
                              memory_order_relaxed);
    }
    atomic_store_explicit(&stats->last_event_ns, time->event_ns,
                          memory_order_relaxed);
    atomic_store_explicit(&stats->last_receipt_ns, time->receipt_ns,
                          memory_order_relaxed);
    atomic_store_explicit(&stats->last_sequence, sequence, memory_order_relaxed);
    atomic_store_explicit(&stats->last_source, time->source, memory_order_relaxed);
    atomic_store_explicit(&stats->last_resolution_ns, time->resolution_ns,
                          memory_order_relaxed);
    const uint32_t source = time->source <= TACT_TIMESTAMP_HARDWARE
        ? time->source : TACT_TIMESTAMP_RECEIPT;
    ring_inc(&stats->source_counts[source]);
    return 1;
}

int tactus_ring_push(tactus_ring *ring, const tact_event *event) {
    if (!ring || !event) return 0;
    const tact_event_time time = {
        .event_ns = event->timestamp_ns,
        .receipt_ns = event->timestamp_ns,
        .source = TACT_TIMESTAMP_RECEIPT,
        .resolution_ns = 0,
    };
    return tactus_ring_push_timed(ring, event, &time, 0);
}

int tactus_ring_push_critical(tactus_ring *ring, const tact_event *event) {
    if (!ring || !event) return 0;
    const tact_event_time time = {
        .event_ns = event->timestamp_ns,
        .receipt_ns = event->timestamp_ns,
        .source = TACT_TIMESTAMP_RECEIPT,
        .resolution_ns = 0,
    };
    return tactus_ring_push_timed(ring, event, &time, 1);
}

static size_t ring_drain_impl(
    tactus_ring *ring, tact_event *out, tact_event_time *time,
    size_t capacity) {
    if (!ring || !ring->slots) return 0;
    size_t count = 0;
    uint64_t tail = atomic_load_explicit(&ring->tail, memory_order_relaxed);
    const uint64_t start_tail = tail;
    uint64_t head = atomic_load_explicit(&ring->head, memory_order_acquire);

    while (count < capacity) {
        if (tail == head) {
            head = atomic_load_explicit(&ring->head, memory_order_acquire);
            if (tail == head) break;
        }
        tactus_ring_slot *slot = &ring->slots[tail & ring->mask];
        if (atomic_load_explicit(&slot->stamp, memory_order_acquire) !=
            tail + 1) {
            break;
        }
        out[count] = slot->event;
        if (time) time[count] = slot->time;
        ++count;
        ++tail;
    }
    if (tail != start_tail) {
        atomic_store_explicit(&ring->tail, tail, memory_order_release);
    }
    return count;
}

size_t tactus_ring_drain(tactus_ring *ring, tact_event *out, size_t capacity) {
    if (!ring || !out) return 0;
    return ring_drain_impl(ring, out, NULL, capacity);
}

size_t tactus_ring_drain_timed(
    tactus_ring *ring, tact_event *out, tact_event_time *time,
    size_t capacity) {
    if (!ring || !out || !time) return 0;
    return ring_drain_impl(ring, out, time, capacity);
}

uint64_t tactus_ring_dropped(const tactus_ring *ring) {
    if (!ring) return 0;
    const tactus_ring_stats *stats = &ring->stats;
    return atomic_load_explicit(&stats->ordinary_dropped, memory_order_relaxed) +
        atomic_load_explicit(&stats->critical_dropped, memory_order_relaxed);
}

void tactus_ring_get_stats(const tactus_ring *ring, tact_statistics *out) {
    if (!ring || !out) return;
    memset(out, 0, sizeof(*out));
    const uint64_t head =
        atomic_load_explicit(&ring->head, memory_order_acquire);
    const uint64_t tail =
        atomic_load_explicit(&ring->tail, memory_order_acquire);
    out->ring_occupancy = head >= tail ? head - tail : 0;
    const tactus_ring_stats *stats = &ring->stats;
    out->ordinary_dropped = atomic_load_explicit(
        &stats->ordinary_dropped, memory_order_relaxed);
    out->critical_dropped = atomic_load_explicit(
        &stats->critical_dropped, memory_order_relaxed);
    out->dropped = out->ordinary_dropped + out->critical_dropped;
    out->enqueue_attempts = atomic_load_explicit(
        &stats->attempts, memory_order_relaxed);
    out->enqueued = atomic_load_explicit(&stats->enqueued, memory_order_relaxed);
    out->ring_high_water = atomic_load_explicit(
        &stats->high_water, memory_order_relaxed);
    out->last_event_ns = atomic_load_explicit(
        &stats->last_event_ns, memory_order_relaxed);
    out->last_receipt_ns = atomic_load_explicit(
        &stats->last_receipt_ns, memory_order_relaxed);
    out->last_sequence = atomic_load_explicit(
        &stats->last_sequence, memory_order_relaxed);
    out->last_source = atomic_load_explicit(
        &stats->last_source, memory_order_relaxed);
    out->last_resolution_ns = atomic_load_explicit(
        &stats->last_resolution_ns, memory_order_relaxed);
    for (size_t i = 0; i < sizeof(stats->source_counts) /
                              sizeof(stats->source_counts[0]); ++i) {
        out->source_counts[i] = atomic_load_explicit(
            &stats->source_counts[i], memory_order_relaxed);
    }
    out->ring_capacity = (uint32_t)ring->capacity;
    out->ring_ordinary_limit = (uint32_t)ring->ordinary_limit;
}

/* ------------------------------------------------------------------------- */
/* Device registry and snapshots                                             */
/* ------------------------------------------------------------------------- */

typedef struct tactus_reg_control {
    uint32_t id;
    tact_control_kind kind;
    uint32_t static_flags;
    tact_control_role role;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t native_type;
    uint32_t native_code;
    int32_t min_value;
    int32_t max_value;
    int32_t neutral_value;
    _Atomic int value_valid;
    _Atomic int32_t value;
    char *name;
    char *unit;
} tactus_reg_control;

typedef struct tactus_reg_output {
    uint32_t id;
    tact_output_kind kind;
    uint32_t flags;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t native_type;
    uint32_t native_code;
    int32_t min_value;
    int32_t max_value;
    uint32_t report_size;
    char *name;
} tactus_reg_output;

typedef struct tactus_reg_contact {
    uint32_t id;
    uint32_t tool;
    int32_t x;
    int32_t y;
    int32_t pressure;
    int32_t tilt_x;
    int32_t tilt_y;
    int active;
} tactus_reg_contact;

typedef enum tactus_output_command_kind {
    TACTUS_OUTPUT_COMMAND_SCALAR = 1,
    TACTUS_OUTPUT_COMMAND_RUMBLE = 2,
    TACTUS_OUTPUT_COMMAND_REPORT = 3
} tactus_output_command_kind;

struct tactus_device_token {
    _Atomic uint32_t refs;
    tact *owner;
    uint32_t id;
    uint32_t class_flags;
    uint32_t vendor_id;
    uint32_t product_id;
    uint32_t bus;
    char *name;
    uint32_t control_count;
    tactus_reg_control *controls;
    uint32_t output_count;
    tactus_reg_output *outputs;
    uint32_t max_contacts;
    tactus_reg_contact contacts[TACTUS_MAX_CONTACTS];
    uint32_t next_frame;
    uint64_t last_event_ns;
};

#ifdef _WIN32
typedef SRWLOCK tactus_core_lock;
static void core_lock_init(void *lock) { InitializeSRWLock((SRWLOCK *)lock); }
static void core_lock_destroy(void *lock) { (void)lock; }
static void core_lock_acquire(void *lock) { AcquireSRWLockExclusive((SRWLOCK *)lock); }
static void core_lock_release(void *lock) { ReleaseSRWLockExclusive((SRWLOCK *)lock); }
#else
typedef pthread_mutex_t tactus_core_lock;
static void core_lock_init(void *lock) {
    pthread_mutex_init((pthread_mutex_t *)lock, NULL);
}
static void core_lock_destroy(void *lock) {
    pthread_mutex_destroy((pthread_mutex_t *)lock);
}
static void core_lock_acquire(void *lock) {
    pthread_mutex_lock((pthread_mutex_t *)lock);
}
static void core_lock_release(void *lock) {
    pthread_mutex_unlock((pthread_mutex_t *)lock);
}
#endif

#ifdef _WIN32
typedef struct tactus_life_sync {
    SRWLOCK lock;
    CONDITION_VARIABLE cond;
} tactus_life_sync;
static void life_init(tactus_life_sync *sync) {
    InitializeSRWLock(&sync->lock);
    InitializeConditionVariable(&sync->cond);
}
static void life_destroy(tactus_life_sync *sync) { (void)sync; }
static void life_lock(tactus_life_sync *sync) { AcquireSRWLockExclusive(&sync->lock); }
static void life_unlock(tactus_life_sync *sync) { ReleaseSRWLockExclusive(&sync->lock); }
static void life_wait(tactus_life_sync *sync) {
    SleepConditionVariableSRW(&sync->cond, &sync->lock, INFINITE, 0);
}
static void life_broadcast(tactus_life_sync *sync) {
    WakeAllConditionVariable(&sync->cond);
}
#else
typedef struct tactus_life_sync {
    pthread_mutex_t lock;
    pthread_cond_t cond;
} tactus_life_sync;
static void life_init(tactus_life_sync *sync) {
    pthread_mutex_init(&sync->lock, NULL);
    pthread_cond_init(&sync->cond, NULL);
}
static void life_destroy(tactus_life_sync *sync) {
    pthread_cond_destroy(&sync->cond);
    pthread_mutex_destroy(&sync->lock);
}
static void life_lock(tactus_life_sync *sync) { pthread_mutex_lock(&sync->lock); }
static void life_unlock(tactus_life_sync *sync) { pthread_mutex_unlock(&sync->lock); }
static void life_wait(tactus_life_sync *sync) {
    pthread_cond_wait(&sync->cond, &sync->lock);
}
static void life_broadcast(tactus_life_sync *sync) {
    pthread_cond_broadcast(&sync->cond);
}
#endif

static char *dup_string(const tact *core, const char *text) {
    if (!text) return NULL;
    const size_t length = strlen(text) + 1;
    char *copy = (char *)core_alloc(core, length);
    if (copy) memcpy(copy, text, length);
    return copy;
}

static void free_device_token(tactus_device_token *device) {
    if (!device) return;
    const tact *core = device->owner;
    if (device->controls) {
        for (uint32_t i = 0; i < device->control_count; ++i) {
            core_free(core, device->controls[i].name);
            core_free(core, device->controls[i].unit);
        }
        core_free(core, device->controls);
    }
    if (device->outputs) {
        for (uint32_t i = 0; i < device->output_count; ++i) {
            core_free(core, device->outputs[i].name);
        }
        core_free(core, device->outputs);
    }
    core_free(core, device->name);
    core_free(core, device);
}

static void device_retain(tactus_device_token *device) {
    if (device) atomic_fetch_add_explicit(&device->refs, 1, memory_order_relaxed);
}

static void device_release(tactus_device_token *device) {
    if (device &&
        atomic_fetch_sub_explicit(&device->refs, 1, memory_order_acq_rel) == 1) {
        free_device_token(device);
    }
}

static tactus_device_token *copy_device_desc(
    tact *owner, const tactus_device_desc *desc) {
    if (!desc) return NULL;
    if (desc->control_count > 0 && !desc->controls) return NULL;
    if (desc->output_count > 0 && !desc->outputs) return NULL;

    tactus_device_token *device =
        (tactus_device_token *)core_calloc(owner, 1, sizeof(*device));
    if (!device) return NULL;

    atomic_init(&device->refs, 1);
    device->owner = owner;
    device->class_flags = desc->class_flags;
    device->vendor_id = desc->vendor_id;
    device->product_id = desc->product_id;
    device->bus = desc->bus;
    device->control_count = desc->control_count;
    device->output_count = desc->output_count;
    device->max_contacts = desc->max_contacts > TACTUS_MAX_CONTACTS
        ? TACTUS_MAX_CONTACTS : desc->max_contacts;
    device->name = dup_string(owner, desc->name);
    if (desc->name && !device->name) {
        device_release(device);
        return NULL;
    }

    if (desc->control_count > 0) {
        device->controls = (tactus_reg_control *)core_calloc(
            owner, desc->control_count, sizeof(*device->controls));
        if (!device->controls) {
            device_release(device);
            return NULL;
        }
    }

    for (uint32_t i = 0; i < desc->control_count; ++i) {
        const tactus_control_desc *src = &desc->controls[i];
        tactus_reg_control *dst = &device->controls[i];
        dst->id = i + 1;
        dst->kind = src->kind;
        dst->static_flags =
            src->flags & (uint32_t)TACT_CONTROL_FLAG_BIPOLAR;
        dst->role = src->role;
        dst->usage_page = src->usage_page;
        dst->usage = src->usage;
        dst->native_type = src->native_type;
        dst->native_code = src->native_code;
        dst->min_value = src->min_value;
        dst->max_value = src->max_value;
        dst->neutral_value = src->neutral_value;
        atomic_init(&dst->value_valid, src->initial_valid ? 1 : 0);
        atomic_init(&dst->value, src->initial_value);
        dst->name = dup_string(owner, src->name);
        dst->unit = dup_string(owner, src->unit);
        if ((src->name && !dst->name) || (src->unit && !dst->unit)) {
            device_release(device);
            return NULL;
        }
    }

    if (desc->output_count > 0) {
        device->outputs = (tactus_reg_output *)core_calloc(
            owner, desc->output_count, sizeof(*device->outputs));
        if (!device->outputs) {
            device_release(device);
            return NULL;
        }
    }
    for (uint32_t i = 0; i < desc->output_count; ++i) {
        const tactus_output_desc *src = &desc->outputs[i];
        tactus_reg_output *dst = &device->outputs[i];
        dst->id = i + 1;
        dst->kind = src->kind;
        dst->flags = src->flags;
        dst->usage_page = src->usage_page;
        dst->usage = src->usage;
        dst->native_type = src->native_type;
        dst->native_code = src->native_code;
        dst->min_value = src->min_value;
        dst->max_value = src->max_value;
        dst->report_size = src->report_size;
        dst->name = dup_string(owner, src->name);
        if (src->name && !dst->name) {
            device_release(device);
            return NULL;
        }
    }
    return device;
}

static int core_is_active(const tact *input) {
    const uint32_t state =
        atomic_load_explicit(&input->capture_state, memory_order_acquire);
    return (state & 3u) == 3u;
}

static int core_accepting_input(const tact *input) {
    if (!core_is_active(input)) return 0;
    const uint64_t enter_epoch =
        atomic_load_explicit(&input->enter_epoch, memory_order_acquire);
    const uint64_t release_epoch =
        atomic_load_explicit(&input->release_epoch, memory_order_acquire);
    return enter_epoch == input->seen_enter_epoch &&
        release_epoch == input->seen_release_epoch;
}

static tact_event_time core_make_time(
    const tact *core, const tactus_submit_time *input, uint64_t legacy_ns) {
    tact_event_time time;
    memset(&time, 0, sizeof(time));
    if (input) {
        time.receipt_ns = input->receipt_ns ? input->receipt_ns : core_now_ns(core);
        uint32_t source = input->source;
        if (source > TACT_TIMESTAMP_HARDWARE) source = TACT_TIMESTAMP_RECEIPT;
        time.source = source;
        time.event_ns = input->event_ns ? input->event_ns : time.receipt_ns;
        if (source == TACT_TIMESTAMP_RECEIPT) {
            time.resolution_ns = 0;
        } else {
            time.resolution_ns = input->resolution_ns ?
                input->resolution_ns :
                atomic_load_explicit(
                    &core->timestamp_resolution_ns, memory_order_relaxed);
        }
    } else {
        /* Legacy callers provided only an event timestamp and no provenance. */
        time.receipt_ns = legacy_ns ? legacy_ns : core_now_ns(core);
        time.event_ns = legacy_ns ? legacy_ns : time.receipt_ns;
        time.source = TACT_TIMESTAMP_RECEIPT;
        time.resolution_ns = 0;
    }
    return time;
}

static void core_emit_with_time(
    tact *core, tactus_device_token *device, const tact_event *event,
    tact_event_time time, int force_receipt) {
    if (force_receipt) {
        time.event_ns = time.receipt_ns;
        time.source = TACT_TIMESTAMP_RECEIPT;
        time.resolution_ns = 0;
    }
    if (device && time.source != TACT_TIMESTAMP_RECEIPT) {
        if (time.event_ns < device->last_event_ns) {
            time.event_ns = device->last_event_ns;
        }
        device->last_event_ns = time.event_ns;
    }
    tact_event out = *event;
    out.timestamp_ns = time.event_ns;
    const int critical =
        out.type == TACT_EVENT_DEVICE_ADDED ||
        out.type == TACT_EVENT_DEVICE_REMOVED ||
        (out.flags &
         (TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC)) != 0;
    tactus_ring_push_timed(&core->ring, &out, &time, critical);
}


static int32_t ephemeral_neutral(const tactus_reg_control *control) {
    switch (control->kind) {
        case TACT_CONTROL_KIND_BUTTON:
        case TACT_CONTROL_KIND_HAT:
            return 0;
        case TACT_CONTROL_KIND_ABSOLUTE_AXIS:
            return control->neutral_value;
        default:
            return 0;
    }
}

static int control_needs_neutralization(const tactus_reg_control *control) {
    if (control->kind == TACT_CONTROL_KIND_BUTTON ||
        control->kind == TACT_CONTROL_KIND_HAT ||
        control->kind == TACT_CONTROL_KIND_ABSOLUTE_AXIS) {
        return atomic_load_explicit(&control->value_valid,
                                    memory_order_relaxed) &&
               atomic_load_explicit(&control->value,
                                    memory_order_relaxed) !=
                   ephemeral_neutral(control);
    }
    return 0;
}

/* Runs on the input thread; control values/contacts are input-thread-owned. */
static void neutralize_device(
    tact *core, tactus_device_token *device, uint64_t timestamp,
    uint32_t flags) {
    for (uint32_t i = 0; i < TACTUS_MAX_CONTACTS; ++i) {
        tactus_reg_contact *contact = &device->contacts[i];
        if (!contact->active) continue;
        const tact_event event = {
            .timestamp_ns = timestamp,
            .type = TACT_EVENT_CONTACT,
            .flags = flags | TACT_EVENT_FLAG_SYNTHETIC,
            .device_id = device->id,
            .data.contact = {
                .contact_id = contact->id,
                .phase = TACT_CONTACT_PHASE_CANCEL,
                .tool = (tact_contact_tool)contact->tool,
                .x = contact->x,
                .y = contact->y,
                .pressure = contact->pressure,
                .tilt_x = contact->tilt_x,
                .tilt_y = contact->tilt_y,
            },
        };
        const tact_event_time event_time = {
            .event_ns = timestamp,
            .receipt_ns = timestamp,
            .source = TACT_TIMESTAMP_RECEIPT,
            .resolution_ns = 0,
        };
        core_emit_with_time(core, device, &event, event_time, 1);
        contact->active = 0;
    }
    for (uint32_t i = 0; i < device->control_count; ++i) {
        tactus_reg_control *control = &device->controls[i];
        if (!control_needs_neutralization(control)) continue;
        const int32_t neutral = ephemeral_neutral(control);
        atomic_store_explicit(&control->value, neutral, memory_order_relaxed);
        atomic_store_explicit(&control->value_valid, 1, memory_order_relaxed);

        const tact_event event = {
            .timestamp_ns = timestamp,
            .type = (control->kind == TACT_CONTROL_KIND_ABSOLUTE_AXIS)
                ? (uint32_t)TACT_EVENT_AXIS
                : (uint32_t)TACT_EVENT_CONTROL,
            .flags = flags | TACT_EVENT_FLAG_SYNTHETIC,
            .device_id = device->id,
            .control_id = control->id,
            .role = control->role,
            .value = neutral,
            .frame = 0,
        };
        const tact_event_time event_time = {
            .event_ns = timestamp,
            .receipt_ns = timestamp,
            .source = TACT_TIMESTAMP_RECEIPT,
            .resolution_ns = 0,
        };
        core_emit_with_time(core, device, &event, event_time, 1);
    }
}

static void neutralize_all_devices(tact *core) {
    const uint64_t timestamp = core_now_ns(core);
    for (size_t i = 0; i < core->device_count; ++i) {
        neutralize_device(
            core, core->devices[i], timestamp, TACT_EVENT_FLAG_SYNTHETIC);
    }
}

tactus_device_token *tactus_core_register_device_deferred(
    tact *core, const tactus_device_desc *desc) {
    if (!core || !desc || !core->device_lock) return NULL;

    tactus_device_token *device = copy_device_desc(core, desc);
    if (!device) return NULL;

    core_lock_acquire(core->device_lock);
    if (core->device_count == core->device_capacity) {
        const size_t next_capacity =
            core->device_capacity ? core->device_capacity * 2 : 8;
        tactus_device_token **next = (tactus_device_token **)core_alloc(
            core, next_capacity * sizeof(*next));
        if (!next) {
            core_lock_release(core->device_lock);
            device_release(device);
            return NULL;
        }
        if (core->device_count > 0) {
            memcpy(next, core->devices,
                   core->device_count * sizeof(*next));
        }
        core_free(core, core->devices);
        core->devices = next;
        core->device_capacity = next_capacity;
    }

    uint32_t id = core->next_device_id + 1;
    if (id == 0) id = 1;
    core->next_device_id = id;
    device->id = id;
    core->devices[core->device_count++] = device;
    core_lock_release(core->device_lock);
    return device;
}

void tactus_core_publish_device_added(
    tact *core, tactus_device_token *device) {
    if (!core || !device) return;
    const uint64_t now = core_now_ns(core);
    const tact_event added = {
        .timestamp_ns = now,
        .type = TACT_EVENT_DEVICE_ADDED,
        .flags = 0,
        .device_id = device->id,
        .control_id = 0,
        .role = TACT_ROLE_NONE,
        .value = 0,
        .frame = 0,
    };
    const tact_event_time time = {
        .event_ns = now, .receipt_ns = now,
        .source = TACT_TIMESTAMP_RECEIPT, .resolution_ns = 0,
    };
    core_emit_with_time(core, device, &added, time, 1);
}

tactus_device_token *tactus_core_register_device(
    tact *core, const tactus_device_desc *desc) {
    tactus_device_token *device = tactus_core_register_device_deferred(core, desc);
    if (device) tactus_core_publish_device_added(core, device);
    return device;
}

int tactus_core_discard_device(
    tact *core, tactus_device_token *device) {
    if (!core || !device || device->owner != core || !core->device_lock) {
        return -1;
    }

    core_lock_acquire(core->device_lock);
    size_t index = core->device_count;
    for (size_t i = 0; i < core->device_count; ++i) {
        if (core->devices[i] == device) {
            index = i;
            break;
        }
    }
    if (index == core->device_count) {
        core_lock_release(core->device_lock);
        return -1;
    }
    for (size_t i = index + 1; i < core->device_count; ++i) {
        core->devices[i - 1] = core->devices[i];
    }
    --core->device_count;
    core_lock_release(core->device_lock);
    device_release(device);
    return 0;
}

int tactus_core_unregister_device(
    tact *core, tactus_device_token *device) {
    if (!core || !device || device->owner != core || !core->device_lock) {
        return -1;
    }

    core_lock_acquire(core->device_lock);
    size_t index = core->device_count;
    for (size_t i = 0; i < core->device_count; ++i) {
        if (core->devices[i] == device) {
            index = i;
            break;
        }
    }
    core_lock_release(core->device_lock);
    if (index == core->device_count) return -1;

    if (core_is_active(core)) {
        neutralize_device(
            core, device, core_now_ns(core), TACT_EVENT_FLAG_SYNTHETIC);
    }

    const uint32_t device_id = device->id;
    core_lock_acquire(core->device_lock);
    for (size_t i = 0; i < core->device_count; ++i) {
        if (core->devices[i] == device) {
            index = i;
            break;
        }
    }
    if (index == core->device_count) {
        core_lock_release(core->device_lock);
        return -1;
    }
    for (size_t i = index + 1; i < core->device_count; ++i) {
        core->devices[i - 1] = core->devices[i];
    }
    --core->device_count;
    core_lock_release(core->device_lock);

    const uint64_t removed_now = core_now_ns(core);
    const tact_event removed = {
        .timestamp_ns = removed_now,
        .type = TACT_EVENT_DEVICE_REMOVED,
        .flags = 0,
        .device_id = device_id,
        .control_id = 0,
        .role = TACT_ROLE_NONE,
        .value = 0,
        .frame = 0,
    };
    const tact_event_time removed_time = {
        .event_ns = removed_now, .receipt_ns = removed_now,
        .source = TACT_TIMESTAMP_RECEIPT, .resolution_ns = 0,
    };
    core_emit_with_time(core, device, &removed, removed_time, 1);
    device_release(device);
    return 0;
}

uint32_t tactus_core_device_id(const tactus_device_token *device) {
    return device ? device->id : 0;
}

void *tactus_core_backend_state(const tact *core, const tact_backend_ops *ops) {
    if (!core || !ops || core->ops != ops) return NULL;
    return core->backend_state;
}

int tactus_core_is_caller_driven(const tact *core) {
    return core ? core->caller_driven : 0;
}

static int32_t normalize_control_value(
    const tactus_reg_control *control, int32_t value) {
    switch (control->kind) {
        case TACT_CONTROL_KIND_BUTTON:
        case TACT_CONTROL_KIND_SWITCH:
            return value != 0 ? 1 : 0;
        case TACT_CONTROL_KIND_HAT:
            if (value < 0) return 0;
            if (value > 8) return 8;
            return value;
        case TACT_CONTROL_KIND_ABSOLUTE_AXIS:
            if (control->min_value < control->max_value) {
                if (value < control->min_value) return control->min_value;
                if (value > control->max_value) return control->max_value;
            }
            return value;
        case TACT_CONTROL_KIND_RELATIVE_AXIS:
        default:
            return value;
    }
}

static uint32_t core_assign_frame(
    tactus_device_token *device, uint32_t frame) {
    if (frame != 0) {
        device->next_frame = frame;
        return frame;
    }
    uint32_t next = device->next_frame + 1;
    if (next == 0) next = 1;
    device->next_frame = next;
    return next;
}

static int32_t core_clamp_axis(int32_t value, int32_t min, int32_t max) {
    if (value < min) return min;
    if (value > max) return max;
    return value;
}

void tactus_core_submit_contact_timed(
    tact *core,
    tactus_device_token *device,
    const tactus_submit_time *time_in,
    uint32_t frame,
    const tact_contact_event *contact) {
    if (!core || !device || device->owner != core || !contact) return;
    if (contact->phase < TACT_CONTACT_PHASE_BEGIN ||
        contact->phase > TACT_CONTACT_PHASE_CANCEL) {
        return;
    }
    if (!core_accepting_input(core)) return;
    tact_event_time time = core_make_time(core, time_in, 0);

    const int32_t x = core_clamp_axis(
        contact->x, 0, TACT_AXIS_FULL_SCALE);
    const int32_t y = core_clamp_axis(
        contact->y, 0, TACT_AXIS_FULL_SCALE);
    const int32_t pressure = core_clamp_axis(
        contact->pressure, 0, TACT_AXIS_FULL_SCALE);
    const int32_t tilt_x = core_clamp_axis(
        contact->tilt_x, -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE);
    const int32_t tilt_y = core_clamp_axis(
        contact->tilt_y, -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE);

    const uint32_t limit = device->max_contacts;
    tactus_reg_contact *slot = NULL;
    for (uint32_t i = 0; i < limit && i < TACTUS_MAX_CONTACTS; ++i) {
        if (device->contacts[i].active &&
            device->contacts[i].id == contact->contact_id) {
            slot = &device->contacts[i];
            break;
        }
    }
    if (!slot && contact->phase == TACT_CONTACT_PHASE_BEGIN) {
        for (uint32_t i = 0; i < limit && i < TACTUS_MAX_CONTACTS; ++i) {
            if (!device->contacts[i].active) {
                slot = &device->contacts[i];
                break;
            }
        }
    }
    if (!slot) return;

    if (contact->phase == TACT_CONTACT_PHASE_BEGIN &&
        !slot->active) {
        slot->id = contact->contact_id;
        slot->active = 1;
    }
    slot->tool = (uint32_t)contact->tool;
    slot->x = x;
    slot->y = y;
    slot->pressure = pressure;
    slot->tilt_x = tilt_x;
    slot->tilt_y = tilt_y;

    tact_contact_event normalized = *contact;
    normalized.x = x;
    normalized.y = y;
    normalized.pressure = pressure;
    normalized.tilt_x = tilt_x;
    normalized.tilt_y = tilt_y;

    const tact_event event = {
        .timestamp_ns = time.event_ns,
        .type = TACT_EVENT_CONTACT,
        .flags = 0,
        .device_id = device->id,
        .frame = core_assign_frame(device, frame),
        .data.contact = normalized,
    };
    core_emit_with_time(core, device, &event, time, 0);

    if (contact->phase == TACT_CONTACT_PHASE_END ||
        contact->phase == TACT_CONTACT_PHASE_CANCEL) {
        slot->active = 0;
    }
}

void tactus_core_submit_contact(
    tact *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tact_contact_event *contact) {
    if (!core || !device) return;
    const tactus_submit_time time = {
        .event_ns = timestamp_ns,
        .receipt_ns = timestamp_ns,
        .source = TACT_TIMESTAMP_RECEIPT,
    };
    tactus_core_submit_contact_timed(core, device, &time, frame, contact);
}

void tactus_core_submit_gesture_timed(
    tact *core,
    tactus_device_token *device,
    const tactus_submit_time *time_in,
    uint32_t frame,
    const tact_gesture_event *gesture) {
    if (!core || !device || device->owner != core || !gesture) return;
    if (gesture->kind <= TACT_GESTURE_NONE ||
        gesture->kind > TACT_GESTURE_ROTATE ||
        gesture->phase < TACT_GESTURE_PHASE_BEGIN ||
        gesture->phase > TACT_GESTURE_PHASE_CANCEL) {
        return;
    }
    if (!core_accepting_input(core)) return;
    const tact_event_time time = core_make_time(core, time_in, 0);

    const tact_event event = {
        .timestamp_ns = time.event_ns,
        .type = TACT_EVENT_GESTURE,
        .flags = 0,
        .device_id = device->id,
        .value = (int32_t)gesture->kind,
        .frame = core_assign_frame(device, frame),
        .data.gesture = *gesture,
    };
    core_emit_with_time(core, device, &event, time, 0);
}

void tactus_core_submit_gesture(
    tact *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tact_gesture_event *gesture) {
    if (!core || !device) return;
    const tactus_submit_time time = {
        .event_ns = timestamp_ns,
        .receipt_ns = timestamp_ns,
        .source = TACT_TIMESTAMP_RECEIPT,
    };
    tactus_core_submit_gesture_timed(core, device, &time, frame, gesture);
}

void tactus_core_submit_text_timed(
    tact *core,
    tactus_device_token *device,
    const tactus_submit_time *time_in,
    uint32_t frame,
    uint32_t codepoint) {
    if (!core || !device || device->owner != core) return;
    if (codepoint == 0 || codepoint > 0x10FFFFu ||
        (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
        return;
    }
    if (!core_accepting_input(core)) return;
    const tact_event_time time = core_make_time(core, time_in, 0);

    const tact_event event = {
        .timestamp_ns = time.event_ns,
        .type = TACT_EVENT_TEXT,
        .flags = 0,
        .device_id = device->id,
        .frame = core_assign_frame(device, frame),
        .data.codepoint = codepoint,
    };
    core_emit_with_time(core, device, &event, time, 0);
}

void tactus_core_submit_text(
    tact *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    uint32_t codepoint) {
    if (!core || !device) return;
    const tactus_submit_time time = {
        .event_ns = timestamp_ns,
        .receipt_ns = timestamp_ns,
        .source = TACT_TIMESTAMP_RECEIPT,
    };
    tactus_core_submit_text_timed(core, device, &time, frame, codepoint);
}

void tactus_core_submit_frame_timed(
    tact *core,
    tactus_device_token *device,
    const tactus_submit_time *time_in,
    uint32_t frame,
    const tactus_frame_entry *entries,
    size_t count) {
    if (!core || !device || device->owner != core) return;
    if (!entries || count == 0) return;
    if (!core_accepting_input(core)) return;
    const tact_event_time time = core_make_time(core, time_in, 0);

    frame = core_assign_frame(device, frame);

    for (size_t i = 0; i < count; ++i) {
        const tactus_frame_entry *entry = &entries[i];
        if (entry->control_id == 0 ||
            entry->control_id > device->control_count) {
            continue;
        }
        tactus_reg_control *control =
            &device->controls[entry->control_id - 1];
        const int32_t value =
            normalize_control_value(control, entry->value);

        if (control->kind != TACT_CONTROL_KIND_RELATIVE_AXIS) {
            atomic_store_explicit(&control->value, value, memory_order_relaxed);
            atomic_store_explicit(&control->value_valid, 1, memory_order_relaxed);
        }

        uint32_t flags = entry->flags;
        if (flags & TACT_EVENT_FLAG_RESYNC) {
            flags |= TACT_EVENT_FLAG_SYNTHETIC;
        }
        const tact_event event = {
            .timestamp_ns = time.event_ns,
            .type =
                (control->kind == TACT_CONTROL_KIND_RELATIVE_AXIS ||
                 control->kind == TACT_CONTROL_KIND_ABSOLUTE_AXIS)
                    ? (uint32_t)TACT_EVENT_AXIS
                    : (uint32_t)TACT_EVENT_CONTROL,
            .flags = flags,
            .device_id = device->id,
            .control_id = control->id,
            .role = control->role,
            .value = value,
            .frame = frame,
        };
        const int force_receipt =
            (flags & (TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC)) != 0;
        core_emit_with_time(core, device, &event, time, force_receipt);
    }
}

void tactus_core_submit_frame(
    tact *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_frame_entry *entries,
    size_t count) {
    if (!core || !device) return;
    const tactus_submit_time time = {
        .event_ns = timestamp_ns,
        .receipt_ns = timestamp_ns,
        .source = TACT_TIMESTAMP_RECEIPT,
    };
    tactus_core_submit_frame_timed(core, device, &time, frame, entries, count);
}

void tactus_core_set_timestamp_hint(
    tact *core, uint32_t source, uint32_t resolution_ns) {
    if (!core) return;
    if (source > TACT_TIMESTAMP_HARDWARE) source = TACT_TIMESTAMP_RECEIPT;
    atomic_store_explicit(
        &core->timestamp_source, source, memory_order_relaxed);
    atomic_store_explicit(
        &core->timestamp_resolution_ns, resolution_ns, memory_order_relaxed);
}

typedef struct tactus_device_list_header {
    tact_free_fn free_fn;
    void *free_user;
    tact_device_list list;
} tactus_device_list_header;

tact_device_list *tact_load_devices(const tact *input) {
    if (!input || !input->device_lock) return NULL;
    tact *core = (tact *)input;
    tactus_device_token **snapshot = NULL;
    size_t count = 0;

    for (;;) {
        core_lock_acquire(core->device_lock);
        const size_t current = core->device_count;
        core_lock_release(core->device_lock);
        if (current == 0) {
            tactus_device_list_header *empty =
                (tactus_device_list_header *)core_calloc(
                    core, 1, sizeof(*empty));
            if (!empty) return NULL;
            empty->free_fn = core->hooks.free;
            empty->free_user = core->hooks.user;
            return &empty->list;
        }
        snapshot = (tactus_device_token **)core_alloc(
            core, current * sizeof(*snapshot));
        if (!snapshot) return NULL;
        core_lock_acquire(core->device_lock);
        if (core->device_count <= current) {
            count = core->device_count;
            for (size_t i = 0; i < count; ++i) {
                snapshot[i] = core->devices[i];
                device_retain(snapshot[i]);
            }
            core_lock_release(core->device_lock);
            break;
        }
        core_lock_release(core->device_lock);
        core_free(core, snapshot);
        snapshot = NULL;
    }

    tactus_device_list_header *header =
        (tactus_device_list_header *)core_calloc(
            core, 1, sizeof(*header));
    if (!header) goto fail;
    header->free_fn = core->hooks.free;
    header->free_user = core->hooks.user;
    tact_device_list *list = &header->list;
    list->items = (tact_device_info *)core_calloc(
        core, count, sizeof(*list->items));
    if (!list->items) goto fail;
    list->count = (uint32_t)count;

    for (uint32_t i = 0; i < list->count; ++i) {
        const tactus_device_token *device = snapshot[i];
        tact_device_info *out = &list->items[i];
        out->id = device->id;
        out->class_flags = device->class_flags;
        out->vendor_id = device->vendor_id;
        out->product_id = device->product_id;
        out->bus = device->bus;
        out->control_count = device->control_count;
        out->max_contacts = device->max_contacts;
        out->output_count = device->output_count;
        out->name = dup_string(core, device->name);
        if (device->name && !out->name) goto fail;

        if (device->control_count > 0) {
            out->controls = (tact_control_info *)core_calloc(
                core, device->control_count, sizeof(*out->controls));
            if (!out->controls) goto fail;
            for (uint32_t c = 0; c < device->control_count; ++c) {
                const tactus_reg_control *src = &device->controls[c];
                tact_control_info *dst = (tact_control_info *)&out->controls[c];
                dst->id = src->id;
                dst->kind = src->kind;
                dst->flags = src->static_flags |
                    (atomic_load_explicit(&src->value_valid,
                                          memory_order_relaxed)
                         ? TACT_CONTROL_FLAG_VALUE_VALID : 0u);
                dst->role = src->role;
                dst->usage_page = src->usage_page;
                dst->usage = src->usage;
                dst->native_type = src->native_type;
                dst->native_code = src->native_code;
                dst->min_value = src->min_value;
                dst->max_value = src->max_value;
                dst->neutral_value = src->neutral_value;
                dst->value = atomic_load_explicit(&src->value,
                                                  memory_order_relaxed);
                dst->name = dup_string(core, src->name);
                dst->unit = dup_string(core, src->unit);
                if ((src->name && !dst->name) ||
                    (src->unit && !dst->unit)) {
                    goto fail;
                }
            }
        }
        if (device->output_count > 0) {
            out->outputs = (tact_output_info *)core_calloc(
                core, device->output_count, sizeof(*out->outputs));
            if (!out->outputs) goto fail;
            for (uint32_t o = 0; o < device->output_count; ++o) {
                const tactus_reg_output *src = &device->outputs[o];
                tact_output_info *dst = (tact_output_info *)&out->outputs[o];
                dst->id = src->id;
                dst->kind = src->kind;
                dst->flags = src->flags;
                dst->usage_page = src->usage_page;
                dst->usage = src->usage;
                dst->native_type = src->native_type;
                dst->native_code = src->native_code;
                dst->min_value = src->min_value;
                dst->max_value = src->max_value;
                dst->report_size = src->report_size;
                dst->name = dup_string(core, src->name);
                if (src->name && !dst->name) goto fail;
            }
        }
    }
    for (size_t i = 0; i < count; ++i) device_release(snapshot[i]);
    core_free(core, snapshot);
    return list;

fail:
    if (snapshot) {
        for (size_t i = 0; i < count; ++i) device_release(snapshot[i]);
        core_free(core, snapshot);
    }
    if (header) tact_unload_devices(&header->list);
    return NULL;
}

void tact_unload_devices(tact_device_list *devices) {
    if (!devices) return;
    tactus_device_list_header *header = (tactus_device_list_header *)(
        (char *)devices - offsetof(tactus_device_list_header, list));
    const tact_free_fn free_fn = header->free_fn;
    void *const free_user = header->free_user;
    if (!free_fn) return;
    if (devices->items) {
        for (uint32_t i = 0; i < devices->count; ++i) {
            tact_device_info *device = &devices->items[i];
            if (device->controls) {
                for (uint32_t c = 0; c < device->control_count; ++c) {
                    free_fn(free_user, (void *)device->controls[c].name);
                    free_fn(free_user, (void *)device->controls[c].unit);
                }
                free_fn(free_user, (void *)device->controls);
            }
            if (device->outputs) {
                for (uint32_t o = 0; o < device->output_count; ++o) {
                    free_fn(free_user, (void *)device->outputs[o].name);
                }
                free_fn(free_user, (void *)device->outputs);
            }
            free_fn(free_user, (void *)device->name);
        }
        free_fn(free_user, devices->items);
    }
    free_fn(free_user, header);
}

const tact_device_info *tact_find_device(
    const tact_device_list *devices, uint32_t device_id) {
    if (!devices || device_id == 0) return NULL;
    for (uint32_t i = 0; i < devices->count; ++i) {
        if (devices->items[i].id == device_id) return &devices->items[i];
    }
    return NULL;
}

const tact_control_info *tact_find_control(
    const tact_device_info *device, uint32_t control_id) {
    if (!device || control_id == 0 || !device->controls) return NULL;
    for (uint32_t i = 0; i < device->control_count; ++i) {
        if (device->controls[i].id == control_id) {
            return &device->controls[i];
        }
    }
    return NULL;
}

const tact_control_info *tact_find_control_by_role(
    const tact_device_info *device, tact_control_role role) {
    if (!device || !device->controls) return NULL;
    for (uint32_t i = 0; i < device->control_count; ++i) {
        if (device->controls[i].role == role) {
            return &device->controls[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------------- */
/* Capture gating and neutralization                                         */
/* ------------------------------------------------------------------------- */

static void core_sync_capture(tact *input) {
    const int active = core_is_active(input);
    const uint64_t release_epoch =
        atomic_load_explicit(&input->release_epoch, memory_order_acquire);
    const uint64_t enter_epoch =
        atomic_load_explicit(&input->enter_epoch, memory_order_acquire);
    int released = 0;

    /* Wait until the public capture state is published before acting on a
     * transition epoch. This keeps core_accepting_input() closed from the
     * epoch increment until the matching state store is visible.  Process a
     * release even if capture was re-entered before the input thread observed
     * it, so held transient values are neutralized before the new entry
     * resyncs them. */
    if (release_epoch != input->seen_release_epoch) {
        input->seen_release_epoch = release_epoch;
        neutralize_all_devices(input);
        released = 1;
    }

    if (enter_epoch != input->seen_enter_epoch && active) {
        if (input->ops && input->ops->flush) {
            input->ops->flush(input->backend_state);
        }
        /* Publish acceptance before sync_state submits RESYNC frames. */
        input->seen_enter_epoch = enter_epoch;
        if (input->ops && input->ops->sync_state) {
            input->ops->sync_state(input->backend_state);
        }
    }

    if (!released && input->last_active && !active) {
        neutralize_all_devices(input);
    }
    input->last_active = active;
}

int tactus_internal_stopping(const tact *input) {
    return input && atomic_load_explicit(&input->stop, memory_order_acquire);
}

/* ------------------------------------------------------------------------- */
/* Input thread lifecycle                                                    */
/* ------------------------------------------------------------------------- */

static void core_record_unavailable(tact *input, const char *reason) {
    input->caps.backend = TACT_BACKEND_NONE;
    input->caps.flags = 0;
    input->caps.backend_name = "none";
    snprintf(input->reason, sizeof(input->reason), "%s", reason);
    input->caps.unavailable_reason = input->reason;
}

static void core_discard_output_commands(tact *input) {
    if (!input || !input->command_lock) return;
    core_lock_acquire(input->command_lock);
    input->command_head = 0;
    input->command_tail = 0;
    input->command_count = 0;
    core_lock_release(input->command_lock);
}

static void core_process_commands(tact *input) {
    if (!input || !input->command_lock || !input->ops) return;
    for (;;) {
        tactus_output_command cmd;
        core_lock_acquire(input->command_lock);
        if (input->command_count == 0) {
            core_lock_release(input->command_lock);
            break;
        }
        cmd = input->commands[input->command_head];
        input->command_head =
            (input->command_head + 1u) % TACTUS_OUTPUT_QUEUE_CAPACITY;
        input->command_count--;
        core_lock_release(input->command_lock);

        int output_rc = -1;
        switch (cmd.kind) {
            case 1:
                if (input->ops->output_scalar) {
                    output_rc = input->ops->output_scalar(
                        input->backend_state, cmd.device_id, cmd.output_id,
                        cmd.value);
                }
                break;
            case 2:
                if (input->ops->rumble) {
                    output_rc = input->ops->rumble(
                        input->backend_state, cmd.device_id, cmd.low, cmd.high,
                        cmd.duration_ms);
                }
                break;
            case 3:
                if (input->ops->output_report) {
                    output_rc = input->ops->output_report(
                        input->backend_state, cmd.device_id, cmd.output_id,
                        cmd.data, cmd.data_size);
                }
                break;
            default:
                break;
        }
        atomic_fetch_add_explicit(
            &input->output_attempts, 1, memory_order_relaxed);
        if (output_rc != 0) {
            atomic_fetch_add_explicit(
                &input->output_failures, 1, memory_order_relaxed);
            atomic_store_explicit(
                &input->last_output_error, output_rc, memory_order_relaxed);
        }
    }
}

static void append_diagnostics_locked(tact *input, const char *fmt, va_list ap) {
    const size_t used = strlen(input->diagnostics);
    if (used + 1 >= sizeof(input->diagnostics)) return;
    const int written = vsnprintf(
        input->diagnostics + used, sizeof(input->diagnostics) - used, fmt, ap);
    if (written < 0) input->diagnostics[used] = '\0';
}

static void append_diagnostics(tact *input, const char *fmt, ...) {
    if (!input || !input->diag_lock) return;
    core_lock_acquire(input->diag_lock);
    va_list ap;
    va_start(ap, fmt);
    append_diagnostics_locked(input, fmt, ap);
    va_end(ap);
    core_lock_release(input->diag_lock);
}

void tactus_core_append_diagnostic(tact *core, const char *line) {
    if (!core || !line || !line[0] || !core->diag_lock) return;
    core_lock_acquire(core->diag_lock);
    const size_t used = strlen(core->diagnostics);
    if (used + 1 < sizeof(core->diagnostics)) {
        if (used > 0) {
            snprintf(core->diagnostics + used,
                     sizeof(core->diagnostics) - used, "; ");
        }
        const size_t after_sep = strlen(core->diagnostics);
        if (after_sep + 1 < sizeof(core->diagnostics)) {
            snprintf(core->diagnostics + after_sep,
                     sizeof(core->diagnostics) - after_sep, "%s", line);
        }
    }
    core_lock_release(core->diag_lock);
}

static uint64_t host_now_ns(void *user) {
    return core_now_ns((const tact *)user);
}
static int host_stopping(void *user) {
    return tactus_internal_stopping((const tact *)user);
}
static uint32_t host_device_id(const tactus_device_token *device) {
    return tactus_core_device_id(device);
}
static tactus_device_token *host_register_device(
    void *user, const tact_device_desc *desc) {
    return tactus_core_register_device((tact *)user, desc);
}
static tactus_device_token *host_register_device_deferred(
    void *user, const tact_device_desc *desc) {
    return tactus_core_register_device_deferred((tact *)user, desc);
}
static void host_publish_device_added(void *user, tactus_device_token *device) {
    tactus_core_publish_device_added((tact *)user, device);
}
static int host_discard_device(void *user, tactus_device_token *device) {
    return tactus_core_discard_device((tact *)user, device);
}
static int host_unregister_device(void *user, tactus_device_token *device) {
    return tactus_core_unregister_device((tact *)user, device);
}
static void host_submit_frame(
    void *user, tactus_device_token *device, const tact_submit_time *time,
    uint32_t frame, const tact_frame_entry *entries, size_t count) {
    tactus_core_submit_frame_timed(
        (tact *)user, device, (const tactus_submit_time *)time,
        frame, (const tact_frame_entry *)entries, count);
}
static void host_submit_contact(
    void *user, tactus_device_token *device, const tact_submit_time *time,
    uint32_t frame, const tact_contact_event *contact) {
    tactus_core_submit_contact_timed(
        (tact *)user, device, (const tactus_submit_time *)time, frame, contact);
}
static void host_submit_gesture(
    void *user, tactus_device_token *device, const tact_submit_time *time,
    uint32_t frame, const tact_gesture_event *gesture) {
    tactus_core_submit_gesture_timed(
        (tact *)user, device, (const tactus_submit_time *)time, frame, gesture);
}
static void host_submit_text(
    void *user, tactus_device_token *device, const tact_submit_time *time,
    uint32_t frame, uint32_t codepoint) {
    tactus_core_submit_text_timed(
        (tact *)user, device, (const tactus_submit_time *)time, frame, codepoint);
}
static void host_set_timestamp_hint(
    void *user, uint32_t source, uint32_t resolution_ns) {
    tactus_core_set_timestamp_hint((tact *)user, source, resolution_ns);
}
static void host_append_diagnostic(void *user, const char *line) {
    tactus_core_append_diagnostic((tact *)user, line);
}

static void core_init_host(tact *input) {
    memset(&input->host, 0, sizeof(input->host));
    input->host.abi_version = TACT_BACKEND_ABI_VERSION;
    input->host.user_data = input;
    input->host.now_ns = host_now_ns;
    input->host.stopping = host_stopping;
    input->host.device_id = host_device_id;
    input->host.register_device = host_register_device;
    input->host.register_device_deferred = host_register_device_deferred;
    input->host.publish_device_added = host_publish_device_added;
    input->host.discard_device = host_discard_device;
    input->host.unregister_device = host_unregister_device;
    input->host.submit_frame = host_submit_frame;
    input->host.submit_contact = host_submit_contact;
    input->host.submit_gesture = host_submit_gesture;
    input->host.submit_text = host_submit_text;
    input->host.set_timestamp_hint = host_set_timestamp_hint;
    input->host.append_diagnostic = host_append_diagnostic;
}

static void core_mark_ready(tact *input) {
    tactus_life_sync *sync = (tactus_life_sync *)input->life_sync;
    life_lock(sync);
    atomic_store_explicit(&input->ready, 1, memory_order_release);
    life_broadcast(sync);
    life_unlock(sync);
}

static void core_fill_capabilities(tact *input) {
    input->caps.requested = input->requested_backend;
    input->caps.compiled_features = input->compiled_features;
    input->caps.fallback_attempts = input->fallback_attempts;
    memcpy(input->caps_diagnostics, input->diagnostics,
           sizeof(input->caps_diagnostics));
    input->caps.diagnostics = input->caps_diagnostics;
    input->caps.timestamp_source = atomic_load_explicit(
        &input->timestamp_source, memory_order_relaxed);
    input->caps.timestamp_resolution_ns = atomic_load_explicit(
        &input->timestamp_resolution_ns, memory_order_relaxed);
}

static int core_start_backend(tact *input) {
    char err[TACTUS_REASON_CAPACITY];
    int started = 0;
    tact_backend selected = TACT_BACKEND_NONE;
    const tact_backend_ops *selected_ops = NULL;
    const char *selected_name = NULL;
    uint32_t failed_attempts = 0;

    for (size_t i = 0; i < input->candidate_count; ++i) {
        const tactus_registry_entry *entry = input->candidate_entries[i];
        const tact_backend_ops *ops = entry->ops;
        if (!ops) continue;
        const tact_backend candidate = entry->selector;
        err[0] = '\0';
        int failed = 0;
#ifdef TACTUS_ENABLE_TEST_HOOKS
        const uint32_t fail_mask = atomic_load_explicit(
            &test_backend_fail_mask, memory_order_acquire);
        if (candidate > TACT_BACKEND_NONE &&
            candidate <= TACT_BACKEND_WAYLAND &&
            (fail_mask & (1u << (unsigned)candidate)) != 0) {
            snprintf(err, sizeof err, "test-injected initialization failure");
            failed = 1;
        }
#endif
        if (!failed) {
            input->ops = ops;
            input->resolved_backend = candidate;
            input->backend_state = NULL;
            tactus_core_set_timestamp_hint(input, TACT_TIMESTAMP_RECEIPT, 0);
            if (ops->start(&input->host, &input->backend_state,
                           err, sizeof err) == 0) {
                started = 1;
                selected = candidate;
                selected_ops = ops;
                selected_name = entry->name;
                break;
            }
            input->backend_state = NULL;
            failed = 1;
        }
        if (!err[0]) {
            snprintf(err, sizeof err, "backend initialization failed");
        }
        ++failed_attempts;
        append_diagnostics(
            input, "%s: %s; ", entry->name ? entry->name : "unknown", err);
        input->candidate_index = i + 1;
        input->ops = NULL;
    }

    input->fallback_attempts = failed_attempts;

    if (!started) {
        input->init_ok = 0;
        if (failed_attempts > 0) {
            char reason[TACTUS_REASON_CAPACITY];
            snprintf(
                reason, sizeof reason, "%sfailed: %s",
                input->requested_backend == TACT_BACKEND_AUTO ? "AUTO " : "",
                input->diagnostics[0] ? input->diagnostics : "no usable backend");
            core_record_unavailable(input, reason);
        } else {
            core_record_unavailable(
                input, "no raw input backend available for this target");
        }
        core_fill_capabilities(input);
        core_mark_ready(input);
        return 0;
    }

    input->ops = selected_ops;
    input->resolved_backend = selected;
    input->init_ok = 1;
    input->caps.backend = selected;
    input->caps.flags = selected_ops->flags;
    input->caps.backend_name =
        selected_name ? selected_name : selected_ops->name;
    input->caps.unavailable_reason = NULL;
    append_diagnostics(
        input, "selected %s",
        input->caps.backend_name ? input->caps.backend_name : "unknown");
    core_fill_capabilities(input);
    core_mark_ready(input);
    return 1;
}

static void input_thread_main(tact *input) {
    if (!core_start_backend(input)) return;

    while (!atomic_load_explicit(&input->stop, memory_order_acquire)) {
        core_sync_capture(input);
        core_process_commands(input);
        if (atomic_load_explicit(&input->stop, memory_order_acquire)) break;
        input->ops->wait(input->backend_state, -1);
    }

    tactus_life_sync *sync = (tactus_life_sync *)input->life_sync;
    life_lock(sync);
    while (!atomic_load_explicit(&input->wake_done, memory_order_acquire)) {
        life_wait(sync);
    }
    life_unlock(sync);
    input->ops->stop(input->backend_state);
    input->backend_state = NULL;
}

#ifdef _WIN32
static DWORD WINAPI input_thread_proc(LPVOID arg) {
    input_thread_main((tact *)arg);
    return 0;
}
#else
static void *input_thread_proc(void *arg) {
    input_thread_main((tact *)arg);
    return NULL;
}
#endif

/* ------------------------------------------------------------------------- */
/* Backend selection                                                         */
/* ------------------------------------------------------------------------- */

/* Selection consumes tactus_registry_entry descriptors from
 * tactus_registry.c; this file has no per-backend selector switch. */

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

/* tactus_ring carries 64-byte alignment requirements for cache-line-separated
 * producer/consumer state, so the containing allocation is manually aligned. */
static tact *core_allocate(const tact_hooks *hooks) {
    void *raw = hooks->alloc(hooks->user, sizeof(tact) + 63u);
    if (!raw) return NULL;
    const uintptr_t aligned =
        ((uintptr_t)raw + 63u) & ~(uintptr_t)63u;
    tact *input = (tact *)aligned;
    memset(input, 0, sizeof(*input));
    input->hooks = *hooks;
    input->alloc_base = raw;
    return input;
}

static void core_deallocate(tact *input) {
    input->hooks.free(input->hooks.user, input->alloc_base);
}

static void core_error_set(
    char *error, size_t error_cap, const char *fmt, ...) {
    if (!error || error_cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(error, error_cap, fmt, ap);
    va_end(ap);
}

tact_config tact_config_default(void) {
    tact_config config;
    memset(&config, 0, sizeof(config));
    config.backend = TACT_BACKEND_AUTO;
    return config;
}

static int core_validate_config(
    const tact_config *cfg, int *preferred_mode, int *explicit_single,
    const tactus_registry_entry **resolved_entry,
    char *error, size_t error_cap) {
    *preferred_mode = cfg->preferred_count > 0;
    *resolved_entry = NULL;
    *explicit_single = 0;

    if (cfg->hooks &&
        ((cfg->hooks->alloc == NULL) != (cfg->hooks->free == NULL))) {
        core_error_set(error, error_cap,
                       "hooks alloc and free must be provided together");
        return -1;
    }
    if (cfg->ring_capacity != 0 &&
        (cfg->ring_capacity < TACTUS_RING_MIN_CAPACITY ||
         cfg->ring_capacity > TACTUS_RING_MAX_CAPACITY ||
         (cfg->ring_capacity & (cfg->ring_capacity - 1u)) != 0)) {
        core_error_set(error, error_cap,
                       "ring_capacity must be a power of two in [64, 65536]");
        return -1;
    }
    if (cfg->preferred_count > 0) {
        if (!cfg->preferred) {
            core_error_set(error, error_cap, "preferred backend list is NULL");
            return -1;
        }
        for (size_t i = 0; i < cfg->preferred_count; ++i) {
            const tact_backend selector = cfg->preferred[i];
            if (!tactus_registry_selector_known(selector) ||
                selector == TACT_BACKEND_NONE ||
                selector == TACT_BACKEND_AUTO ||
                selector == TACT_BACKEND_CUSTOM) {
                core_error_set(error, error_cap,
                               "invalid preferred backend selector %d",
                               (int)selector);
                return -1;
            }
        }
        return 0;
    }
    if (cfg->registered_name && cfg->backend != TACT_BACKEND_CUSTOM) {
        core_error_set(error, error_cap,
                       "registered_name requires TACT_BACKEND_CUSTOM");
        return -1;
    }
    if (cfg->backend == TACT_BACKEND_CUSTOM) {
        if (!cfg->registered_name || !cfg->registered_name[0]) {
            core_error_set(error, error_cap,
                           "custom backend requires a registered name");
            return -1;
        }
        const tactus_registry_entry *entry =
            tactus_registry_find_name(cfg->registered_name);
        if (!entry || entry->selector != TACT_BACKEND_CUSTOM) {
            core_error_set(error, error_cap, "backend '%s' is not registered",
                           cfg->registered_name);
            return -1;
        }
        *resolved_entry = entry;
        *explicit_single = 1;
        return 0;
    }
    if (cfg->backend == TACT_BACKEND_AUTO || cfg->backend == TACT_BACKEND_NONE) {
        return 0;
    }
    if (!tactus_registry_selector_known(cfg->backend)) {
        core_error_set(error, error_cap, "invalid backend selector %d",
                       (int)cfg->backend);
        return -1;
    }
    const tactus_registry_entry *entry =
        tactus_registry_find_selector(cfg->backend);
    if (!entry) {
        core_error_set(error, error_cap,
                       "backend '%s' is not compiled for this target",
                       tactus_registry_selector_name(cfg->backend));
        return -1;
    }
    *resolved_entry = entry;
    *explicit_single = 1;
    return 0;
}

static size_t core_max_candidates(
    tact_backend requested, size_t preferred_count, int preferred_mode) {
    if (preferred_mode) return preferred_count;
    if (requested == TACT_BACKEND_AUTO) return TACTUS_REGISTRY_MAX_ENTRIES;
    if (requested != TACT_BACKEND_NONE) return 1;
    return 0;
}

static void core_build_candidates(
    tact *input, tact_backend requested, const tact_config *cfg,
    int preferred_mode, const tactus_registry_entry *explicit_entry,
    size_t max_candidates) {
    if (max_candidates == 0) return;
    if (preferred_mode) {
        for (size_t i = 0; i < cfg->preferred_count; ++i) {
            const tactus_registry_entry *entry =
                tactus_registry_find_selector(cfg->preferred[i]);
            if (!entry) {
                append_diagnostics(input, "%s: not compiled for this target; ",
                    tactus_registry_selector_name(cfg->preferred[i]));
                continue;
            }
            input->candidate_entries[input->candidate_count++] = entry;
        }
    } else if (requested == TACT_BACKEND_AUTO) {
        input->candidate_count = tactus_registry_collect_auto(
            input->candidate_entries, max_candidates);
    } else if (requested != TACT_BACKEND_NONE && explicit_entry) {
        input->candidate_entries[0] = explicit_entry;
        input->candidate_count = 1;
    }
}

tact *tact_open(const tact_config *config) {
    tact_config defaults = tact_config_default();
    const tact_config *cfg = config ? config : &defaults;
    char *error = cfg->error;
    const size_t error_cap = cfg->error_capacity;
    if (error && error_cap > 0) error[0] = '\0';

    int preferred_mode = 0;
    int explicit_single = 0;
    const tactus_registry_entry *resolved_entry = NULL;
    if (core_validate_config(cfg, &preferred_mode, &explicit_single,
                             &resolved_entry, error, error_cap) != 0) {
        return NULL;
    }

    tact_hooks hooks = { 0 };
    if (cfg->hooks) {
        hooks = *cfg->hooks;
        if (!hooks.alloc) {
            hooks.alloc = default_alloc;
            hooks.free = default_free;
        }
    } else {
        hooks.alloc = default_alloc;
        hooks.free = default_free;
    }
    tact *input = core_allocate(&hooks);
    if (!input) {
        core_error_set(error, error_cap, "handle allocation failed");
        return NULL;
    }
    input->caller_driven = cfg->caller_driven ? 1 : 0;
    input->compiled_features = tactus_registry_compiled_features();
    input->requested_backend = preferred_mode ? TACT_BACKEND_AUTO : cfg->backend;
    input->resolved_backend = TACT_BACKEND_NONE;
    input->caps = (tact_capabilities){
        .requested = input->requested_backend,
        .backend = TACT_BACKEND_NONE,
        .flags = 0,
        .backend_name = "none",
        .unavailable_reason = NULL,
        .compiled_features = input->compiled_features,
        .timestamp_source = TACT_TIMESTAMP_RECEIPT,
        .timestamp_resolution_ns = 0,
        .fallback_attempts = 0,
        .diagnostics = input->caps_diagnostics,
    };
    core_init_host(input);
    atomic_init(&input->output_attempts, 0);
    atomic_init(&input->output_failures, 0);
    atomic_init(&input->last_output_error, 0);
    atomic_init(&input->timestamp_source, TACT_TIMESTAMP_RECEIPT);
    atomic_init(&input->timestamp_resolution_ns, 0);
    atomic_init(&input->capture_state, 0);
    atomic_init(&input->release_epoch, 0);
    atomic_init(&input->enter_epoch, 0);
    atomic_init(&input->stop, 0);
    atomic_init(&input->ready, 0);
    atomic_init(&input->wake_done, 0);
    atomic_init(&input->started, 0);

    const char *failure = NULL;
    if (tactus_ring_init_alloc(
            &input->ring, cfg->ring_capacity,
            input->hooks.alloc, input->hooks.free,
            input->hooks.user) != 0) {
        failure = "ring allocation failed";
        goto fail;
    }
    input->device_lock = core_calloc(input, 1, sizeof(tactus_core_lock));
    if (!input->device_lock) {
        failure = "device lock allocation failed";
        goto fail;
    }
    core_lock_init(input->device_lock);
    input->command_lock = core_calloc(input, 1, sizeof(tactus_core_lock));
    if (!input->command_lock) {
        failure = "command lock allocation failed";
        goto fail;
    }
    core_lock_init(input->command_lock);
    input->diag_lock = core_calloc(input, 1, sizeof(tactus_core_lock));
    if (!input->diag_lock) {
        failure = "diagnostic lock allocation failed";
        goto fail;
    }
    core_lock_init(input->diag_lock);
    input->life_sync = core_calloc(input, 1, sizeof(tactus_life_sync));
    if (!input->life_sync) {
        failure = "lifecycle synchronization allocation failed";
        goto fail;
    }
    life_init((tactus_life_sync *)input->life_sync);

    const size_t max_candidates = core_max_candidates(
        input->requested_backend, cfg->preferred_count, preferred_mode);
    if (max_candidates > 0) {
        input->candidate_entries =
            (const tactus_registry_entry **)core_calloc(
                input, max_candidates, sizeof(*input->candidate_entries));
        if (!input->candidate_entries) {
            failure = "candidate allocation failed";
            goto fail;
        }
    }
    core_build_candidates(input, input->requested_backend, cfg, preferred_mode,
                          resolved_entry, max_candidates);

    if (input->candidate_count == 0) {
        if (input->requested_backend == TACT_BACKEND_NONE) {
            core_record_unavailable(
                input, "raw input disabled (TACT_BACKEND_NONE requested)");
        } else if (preferred_mode && input->diagnostics[0]) {
            char reason[TACTUS_REASON_CAPACITY];
            snprintf(reason, sizeof reason,
                     "no preferred backend available: %s", input->diagnostics);
            core_record_unavailable(input, reason);
        } else {
            core_record_unavailable(
                input, "no raw input backend compiled for this target");
        }
        core_fill_capabilities(input);
        return input;
    }

    if (input->caller_driven) {
        const int started = core_start_backend(input);
        if (explicit_single && !started) {
            core_error_set(
                error, error_cap, "%s",
                input->caps.unavailable_reason
                    ? input->caps.unavailable_reason
                    : "backend initialization failed");
            tact_close(input);
            return NULL;
        }
        return input;
    }

#ifdef _WIN32
    input->thread = CreateThread(NULL, 0, input_thread_proc, input, 0, NULL);
    if (!input->thread) {
        core_record_unavailable(input, "failed to start input thread");
        core_fill_capabilities(input);
        if (explicit_single) {
            core_error_set(error, error_cap, "failed to start input thread");
            tact_close(input);
            return NULL;
        }
        return input;
    }
#else
    const int rc = pthread_create(&input->thread, NULL, input_thread_proc, input);
    if (rc != 0) {
        char reason[64];
        snprintf(reason, sizeof reason, "failed to start input thread (%d)", rc);
        core_record_unavailable(input, reason);
        core_fill_capabilities(input);
        if (explicit_single) {
            core_error_set(error, error_cap, "%s", reason);
            tact_close(input);
            return NULL;
        }
        return input;
    }
    input->thread_started = 1;
#endif

    tactus_life_sync *sync = (tactus_life_sync *)input->life_sync;
    life_lock(sync);
    while (!atomic_load_explicit(&input->ready, memory_order_acquire)) {
        life_wait(sync);
    }
    life_unlock(sync);
    if (explicit_single && !input->init_ok) {
        core_error_set(
            error, error_cap, "%s",
            input->caps.unavailable_reason ? input->caps.unavailable_reason
                                           : "backend initialization failed");
        tact_close(input);
        return NULL;
    }
    return input;

fail:
    core_error_set(error, error_cap, "%s", failure);
    tact_close(input);
    return NULL;
}

void tact_close(tact *input) {
    if (!input) return;

    atomic_store_explicit(&input->stop, 1, memory_order_release);
    if (input->caller_driven) {
        if (input->ops && input->init_ok) {
            input->ops->stop(input->backend_state);
            input->backend_state = NULL;
        }
    } else {
        if (input->ops && input->init_ok) {
            input->ops->wake(input->backend_state);
        }
        if (input->life_sync) {
            tactus_life_sync *sync = (tactus_life_sync *)input->life_sync;
            life_lock(sync);
            atomic_store_explicit(&input->wake_done, 1, memory_order_release);
            life_broadcast(sync);
            life_unlock(sync);
        }
#ifdef _WIN32
        if (input->thread) {
            WaitForSingleObject((HANDLE)input->thread, INFINITE);
            CloseHandle((HANDLE)input->thread);
        }
#else
        if (input->thread_started) {
            pthread_join(input->thread, NULL);
        }
#endif
    }

    if (input->device_lock) {
        core_lock_acquire(input->device_lock);
        for (size_t i = 0; i < input->device_count; ++i) {
            device_release(input->devices[i]);
        }
        input->device_count = 0;
        core_lock_release(input->device_lock);
        core_lock_destroy(input->device_lock);
        core_free(input, input->device_lock);
    }
    if (input->command_lock) {
        core_discard_output_commands(input);
        core_lock_destroy(input->command_lock);
        core_free(input, input->command_lock);
    }
    if (input->diag_lock) {
        core_lock_destroy(input->diag_lock);
        core_free(input, input->diag_lock);
    }
    if (input->life_sync) {
        life_destroy((tactus_life_sync *)input->life_sync);
        core_free(input, input->life_sync);
    }
    core_free(input, input->candidate_entries);
    core_free(input, input->devices);
    tactus_ring_destroy(&input->ring);
    core_deallocate(input);
}

const tact_capabilities *tact_capabilities_get(const tact *input) {
    return input ? &input->caps : NULL;
}

static uint32_t output_kind_feature(tact_output_kind kind) {
    switch (kind) {
        case TACT_OUTPUT_KIND_RUMBLE: return TACT_FEATURE_OUTPUT_RUMBLE;
        case TACT_OUTPUT_KIND_LED: return TACT_FEATURE_OUTPUT_LED;
        case TACT_OUTPUT_KIND_FEATURE_REPORT:
        case TACT_OUTPUT_KIND_OUTPUT_REPORT:
            return TACT_FEATURE_OUTPUT_REPORT;
        default: return 0;
    }
}

static uint32_t device_base_features(
    uint32_t class_flags, uint32_t max_contacts, uint32_t output_count) {
    uint32_t mask = 0;
    if (max_contacts > 0) mask |= TACT_FEATURE_CONTACTS;
    if ((class_flags & TACT_DEVICE_CLASS_GAMEPAD) != 0) {
        mask |= TACT_FEATURE_GAMEPAD;
    }
    if ((class_flags & TACT_DEVICE_CLASS_TABLET) != 0) {
        mask |= TACT_FEATURE_CONTACTS;
    }
    if (output_count > 0) mask |= TACT_FEATURE_OUTPUT;
    return mask;
}

uint32_t tact_device_features_get(const tact_device_info *device) {
    if (!device) return 0;
    uint32_t mask = device_base_features(
        device->class_flags, device->max_contacts, device->output_count);
    for (uint32_t i = 0; i < device->output_count; ++i) {
        mask |= output_kind_feature(device->outputs[i].kind);
    }
    return mask;
}

int tact_set_capture(tact *input, int focused, int captured) {
    if (!input) return -1;

    const uint32_t old_state =
        atomic_load_explicit(&input->capture_state, memory_order_acquire);
    const uint32_t new_state =
        (focused ? 1u : 0u) | (captured ? 1u : 0u) << 1;
    if (old_state == new_state) return 0;

    const int old_active = (old_state & 3u) == 3u;
    const int new_active = (new_state & 3u) == 3u;

    if (old_active && !new_active) {
        atomic_fetch_add_explicit(&input->release_epoch, 1, memory_order_acq_rel);
    }
    if (!old_active && new_active) {
        atomic_fetch_add_explicit(&input->enter_epoch, 1, memory_order_acq_rel);
    }

    atomic_store_explicit(&input->capture_state, new_state, memory_order_release);
    if (input->ops && input->init_ok) {
        input->ops->wake(input->backend_state);
    }
    return 0;
}

size_t tact_drain(tact *input, tact_event *out, size_t capacity) {
    if (!input || !out || capacity == 0) return 0;
    return tactus_ring_drain(&input->ring, out, capacity);
}

int tact_poll_event(tact *input, tact_event *out) {
    if (!input || !out) return -1;
    return tactus_ring_drain(&input->ring, out, 1) == 1 ? 1 : 0;
}

int tactus_core_service(tact *input, int timeout_ms) {
    if (!input || !input->caller_driven) return -1;
    core_sync_capture(input);
    core_process_commands(input);
    if (!input->ops || !input->init_ok ||
        atomic_load_explicit(&input->stop, memory_order_acquire)) {
        return 0;
    }
    input->ops->wait(input->backend_state, timeout_ms);
    if (atomic_load_explicit(&input->stop, memory_order_acquire)) return 0;
    core_sync_capture(input);
    core_process_commands(input);
    return 0;
}

int tact_wait_event(tact *input, tact_event *out, int timeout_ms) {
    if (!input || !out || !input->caller_driven) return -1;
    if (tactus_core_service(input, 0) != 0) return -1;
    if (tactus_ring_drain(&input->ring, out, 1) == 1) return 1;
    if (!input->ops || !input->init_ok ||
        atomic_load_explicit(&input->stop, memory_order_acquire)) {
        return 0;
    }
    input->ops->wait(input->backend_state, timeout_ms);
    if (atomic_load_explicit(&input->stop, memory_order_acquire)) return 0;
    core_sync_capture(input);
    core_process_commands(input);
    return tactus_ring_drain(&input->ring, out, 1) == 1 ? 1 : 0;
}

size_t tact_drain_timed(
    tact *input, tact_event *out, tact_event_time *time, size_t capacity) {
    if (!input || !out || !time || capacity == 0) return 0;
    return tactus_ring_drain_timed(&input->ring, out, time, capacity);
}

int tact_statistics_get(const tact *input, tact_statistics *out) {
    if (!input || !out) return -1;
    tactus_ring_get_stats(&input->ring, out);
    out->output_attempts = atomic_load_explicit(
        &input->output_attempts, memory_order_relaxed);
    out->output_failures = atomic_load_explicit(
        &input->output_failures, memory_order_relaxed);
    out->last_output_error = atomic_load_explicit(
        &input->last_output_error, memory_order_relaxed);
    return 0;
}

static tactus_device_token *core_find_device_locked(
    tact *core, uint32_t device_id) {
    if (!core || device_id == 0) return NULL;
    for (size_t i = 0; i < core->device_count; ++i) {
        if (core->devices[i]->id == device_id) return core->devices[i];
    }
    return NULL;
}

static tactus_reg_output *core_find_output_locked(
    tactus_device_token *device, uint32_t output_id) {
    if (!device || output_id == 0) return NULL;
    for (uint32_t i = 0; i < device->output_count; ++i) {
        if (device->outputs[i].id == output_id) return &device->outputs[i];
    }
    return NULL;
}

static int core_enqueue_output_command(
    tact *input, const tactus_output_command *cmd) {
    if (!input || !cmd || !input->command_lock || !input->ops) return -1;
    if (!atomic_load_explicit(&input->ready, memory_order_acquire) ||
        !input->init_ok) {
        return -1;
    }
    core_lock_acquire(input->command_lock);
    if (input->command_count == TACTUS_OUTPUT_QUEUE_CAPACITY) {
        core_lock_release(input->command_lock);
        return -1;
    }
    input->commands[input->command_tail] = *cmd;
    input->command_tail =
        (input->command_tail + 1u) % TACTUS_OUTPUT_QUEUE_CAPACITY;
    input->command_count++;
    core_lock_release(input->command_lock);
    input->ops->wake(input->backend_state);
    return 0;
}

int tact_set_output(
    tact *input, uint32_t device_id, uint32_t output_id, int32_t value) {
    if (!input || !input->device_lock || !input->ops ||
        !input->ops->output_scalar) {
        return -1;
    }
    core_lock_acquire(input->device_lock);
    tactus_device_token *device = core_find_device_locked(input, device_id);
    tactus_reg_output *output = core_find_output_locked(device, output_id);
    if (!output || output->kind != TACT_OUTPUT_KIND_LED) {
        core_lock_release(input->device_lock);
        return -1;
    }
    if (output->max_value > output->min_value) {
        value = core_clamp_axis(value, output->min_value, output->max_value);
    }
    core_lock_release(input->device_lock);

    tactus_output_command cmd = {
        .kind = 1,
        .device_id = device_id,
        .output_id = output_id,
        .value = value,
    };
    return core_enqueue_output_command(input, &cmd);
}

int tact_rumble(
    tact *input, uint32_t device_id, int32_t low, int32_t high,
    uint32_t duration_ms) {
    if (!input || !input->device_lock || !input->ops || !input->ops->rumble) {
        return -1;
    }
    core_lock_acquire(input->device_lock);
    tactus_device_token *device = core_find_device_locked(input, device_id);
    int has_rumble = 0;
    if (device) {
        for (uint32_t i = 0; i < device->output_count; ++i) {
            if (device->outputs[i].kind == TACT_OUTPUT_KIND_RUMBLE) {
                has_rumble = 1;
                break;
            }
        }
    }
    core_lock_release(input->device_lock);
    if (!has_rumble) return -1;

    if (low < 0) low = 0;
    if (low > 65535) low = 65535;
    if (high < 0) high = 0;
    if (high > 65535) high = 65535;

    tactus_output_command cmd = {
        .kind = 2,
        .device_id = device_id,
        .low = low,
        .high = high,
        .duration_ms = duration_ms,
    };
    return core_enqueue_output_command(input, &cmd);
}

int tact_send_output_report(
    tact *input, uint32_t device_id, uint32_t output_id,
    const void *data, size_t size) {
    if (!input || !input->device_lock || !input->ops ||
        !input->ops->output_report || !data || size == 0 ||
        size > TACTUS_OUTPUT_REPORT_MAX) {
        return -1;
    }
    core_lock_acquire(input->device_lock);
    tactus_device_token *device = core_find_device_locked(input, device_id);
    tactus_reg_output *output = core_find_output_locked(device, output_id);
    if (!output ||
        (output->kind != TACT_OUTPUT_KIND_FEATURE_REPORT &&
         output->kind != TACT_OUTPUT_KIND_OUTPUT_REPORT) ||
        output->report_size == 0 || size != output->report_size) {
        core_lock_release(input->device_lock);
        return -1;
    }
    core_lock_release(input->device_lock);

    tactus_output_command cmd = { .kind = 3 };
    cmd.device_id = device_id;
    cmd.output_id = output_id;
    cmd.data_size = (uint32_t)size;
    memcpy(cmd.data, data, size);
    return core_enqueue_output_command(input, &cmd);
}
