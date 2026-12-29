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

void tactus_ring_init(tactus_ring *ring) {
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
    for (size_t i = 0; i < TACTUS_RING_CAPACITY; ++i) {
        atomic_init(&ring->slots[i].stamp, 0);
    }
}

static void ring_update_high_water(tactus_ring *ring, uint64_t occupancy) {
    uint64_t old = atomic_load_explicit(
        &ring->stats.high_water, memory_order_relaxed);
    while (occupancy > old) {
        if (atomic_compare_exchange_weak_explicit(
                &ring->stats.high_water, &old, occupancy,
                memory_order_relaxed, memory_order_relaxed)) {
            break;
        }
    }
}

int tactus_ring_push_timed(
    tactus_ring *ring, const tact_event *event,
    const tact_event_time *time, int critical) {
    if (!ring || !event || !time) return 0;
    tactus_ring_stats *stats = &ring->stats;
    atomic_fetch_add_explicit(&stats->attempts, 1, memory_order_relaxed);
    const uint64_t head =
        atomic_load_explicit(&ring->head, memory_order_relaxed);
    const uint64_t tail =
        atomic_load_explicit(&ring->tail, memory_order_acquire);
    const uint64_t limit =
        critical ? TACTUS_RING_CAPACITY : TACTUS_RING_ORDINARY_LIMIT;

    if (head - tail >= limit) {
        atomic_fetch_add_explicit(
            critical ? &stats->critical_dropped : &stats->ordinary_dropped,
            1, memory_order_relaxed);
        return 0;
    }

    const uint64_t sequence = head + 1;
    tactus_ring_slot *slot = &ring->slots[head & TACTUS_RING_MASK];
    slot->event = *event;
    slot->event.timestamp_ns = time->event_ns;
    slot->time = *time;
    slot->time.event_ns = time->event_ns;
    slot->time.sequence = sequence;
    atomic_store_explicit(&slot->stamp, sequence, memory_order_release);
    atomic_store_explicit(&ring->head, sequence, memory_order_release);

    atomic_fetch_add_explicit(&stats->enqueued, 1, memory_order_relaxed);
    ring_update_high_water(ring, sequence - tail);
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
    atomic_fetch_add_explicit(
        &stats->source_counts[source], 1, memory_order_relaxed);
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
    size_t count = 0;
    uint64_t tail = atomic_load_explicit(&ring->tail, memory_order_relaxed);
    const uint64_t start_tail = tail;
    uint64_t head = atomic_load_explicit(&ring->head, memory_order_acquire);

    while (count < capacity) {
        if (tail == head) {
            head = atomic_load_explicit(&ring->head, memory_order_acquire);
            if (tail == head) break;
        }
        tactus_ring_slot *slot = &ring->slots[tail & TACTUS_RING_MASK];
        /* Producer publishes stamp before head; a mismatching stamp cannot be
         * consumed safely, so stop this batch and retry on the next drain. */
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
    out->ring_capacity = TACTUS_RING_CAPACITY;
    out->ring_ordinary_limit = TACTUS_RING_ORDINARY_LIMIT;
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
    int value_valid;
    int32_t value;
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

struct tactus_output_command {
    struct tactus_output_command *next;
    tactus_output_command_kind kind;
    uint32_t device_id;
    uint32_t output_id;
    int32_t value;
    int32_t low;
    int32_t high;
    uint32_t duration_ms;
    uint8_t *data;
    size_t data_size;
};

struct tactus_device_token {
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

static char *dup_string(const char *text) {
    if (!text) return NULL;
    const size_t length = strlen(text) + 1;
    char *copy = (char *)malloc(length);
    if (copy) memcpy(copy, text, length);
    return copy;
}

static void free_device_token(tactus_device_token *device) {
    if (!device) return;
    if (device->controls) {
        for (uint32_t i = 0; i < device->control_count; ++i) {
            free(device->controls[i].name);
            free(device->controls[i].unit);
        }
        free(device->controls);
    }
    if (device->outputs) {
        for (uint32_t i = 0; i < device->output_count; ++i) {
            free(device->outputs[i].name);
        }
        free(device->outputs);
    }
    free(device->name);
    free(device);
}

static tactus_device_token *copy_device_desc(
    tact *owner, const tactus_device_desc *desc) {
    if (!desc) return NULL;
    if (desc->control_count > 0 && !desc->controls) return NULL;
    if (desc->output_count > 0 && !desc->outputs) return NULL;

    tactus_device_token *device =
        (tactus_device_token *)calloc(1, sizeof(*device));
    if (!device) return NULL;

    device->owner = owner;
    device->class_flags = desc->class_flags;
    device->vendor_id = desc->vendor_id;
    device->product_id = desc->product_id;
    device->bus = desc->bus;
    device->control_count = desc->control_count;
    device->output_count = desc->output_count;
    device->max_contacts = desc->max_contacts > TACTUS_MAX_CONTACTS
        ? TACTUS_MAX_CONTACTS : desc->max_contacts;
    device->name = dup_string(desc->name);
    if (desc->name && !device->name) {
        free_device_token(device);
        return NULL;
    }

    if (desc->control_count > 0) {
        device->controls = (tactus_reg_control *)calloc(
            desc->control_count, sizeof(*device->controls));
        if (!device->controls) {
            free_device_token(device);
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
        dst->value_valid = src->initial_valid ? 1 : 0;
        dst->value = src->initial_value;
        dst->name = dup_string(src->name);
        dst->unit = dup_string(src->unit);
        if ((src->name && !dst->name) || (src->unit && !dst->unit)) {
            free_device_token(device);
            return NULL;
        }
    }

    if (desc->output_count > 0) {
        device->outputs = (tactus_reg_output *)calloc(
            desc->output_count, sizeof(*device->outputs));
        if (!device->outputs) {
            free_device_token(device);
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
        dst->name = dup_string(src->name);
        if (src->name && !dst->name) {
            free_device_token(device);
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
        time.receipt_ns = input->receipt_ns ? input->receipt_ns : tact_now_ns();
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
        time.receipt_ns = legacy_ns ? legacy_ns : tact_now_ns();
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
        return control->value_valid &&
               control->value != ephemeral_neutral(control);
    }
    return 0;
}

/* Caller holds device_lock. */
static void neutralize_device_locked(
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
        control->value = neutral;
        control->value_valid = 1;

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
    const uint64_t timestamp = tact_now_ns();
    core_lock_acquire(core->device_lock);
    for (size_t i = 0; i < core->device_count; ++i) {
        neutralize_device_locked(
            core, core->devices[i], timestamp, TACT_EVENT_FLAG_SYNTHETIC);
    }
    core_lock_release(core->device_lock);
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
        tactus_device_token **next = (tactus_device_token **)realloc(
            core->devices, next_capacity * sizeof(*next));
        if (!next) {
            core_lock_release(core->device_lock);
            free_device_token(device);
            return NULL;
        }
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
    const uint64_t now = tact_now_ns();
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
    free_device_token(device);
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
    if (index == core->device_count) {
        core_lock_release(core->device_lock);
        return -1;
    }

    if (core_is_active(core)) {
        neutralize_device_locked(
            core, device, tact_now_ns(), TACT_EVENT_FLAG_SYNTHETIC);
    }

    const uint32_t device_id = device->id;
    for (size_t i = index + 1; i < core->device_count; ++i) {
        core->devices[i - 1] = core->devices[i];
    }
    --core->device_count;
    core_lock_release(core->device_lock);

    const uint64_t removed_now = tact_now_ns();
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
    free_device_token(device);
    return 0;
}

uint32_t tactus_core_device_id(const tactus_device_token *device) {
    return device ? device->id : 0;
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

    core_lock_acquire(core->device_lock);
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
            control->value = value;
            control->value_valid = 1;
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
    core_lock_release(core->device_lock);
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

tact_device_list *tact_load_devices(const tact *input) {
    if (!input || !input->device_lock) return NULL;

    tact_device_list *list =
        (tact_device_list *)calloc(1, sizeof(*list));
    if (!list) return NULL;

    tact *core = (tact *)input;
    core_lock_acquire(core->device_lock);
    const uint32_t count = (uint32_t)core->device_count;
    if (count == 0) {
        core_lock_release(core->device_lock);
        return list;
    }
    list->items =
        (tact_device_info *)calloc(count, sizeof(*list->items));
    if (!list->items) {
        core_lock_release(core->device_lock);
        free(list);
        return NULL;
    }
    list->count = count;

    for (uint32_t i = 0; i < count; ++i) {
        const tactus_device_token *device = core->devices[i];
        tact_device_info *out = &list->items[i];
        out->id = device->id;
        out->class_flags = device->class_flags;
        out->vendor_id = device->vendor_id;
        out->product_id = device->product_id;
        out->bus = device->bus;
        out->control_count = device->control_count;
        out->max_contacts = device->max_contacts;
        out->output_count = device->output_count;
        out->name = dup_string(device->name);
        if (device->name && !out->name) goto snapshot_fail;

        if (device->control_count > 0) {
            out->controls = (tact_control_info *)calloc(
                device->control_count, sizeof(*out->controls));
            if (!out->controls) goto snapshot_fail;
            for (uint32_t c = 0; c < device->control_count; ++c) {
                const tactus_reg_control *src = &device->controls[c];
                tact_control_info *dst =
                    (tact_control_info *)&out->controls[c];
                dst->id = src->id;
                dst->kind = src->kind;
                dst->flags = src->static_flags |
                    (src->value_valid ? TACT_CONTROL_FLAG_VALUE_VALID : 0u);
                dst->role = src->role;
                dst->usage_page = src->usage_page;
                dst->usage = src->usage;
                dst->native_type = src->native_type;
                dst->native_code = src->native_code;
                dst->min_value = src->min_value;
                dst->max_value = src->max_value;
                dst->neutral_value = src->neutral_value;
                dst->value = src->value;
                dst->name = dup_string(src->name);
                dst->unit = dup_string(src->unit);
                if ((src->name && !dst->name) ||
                    (src->unit && !dst->unit)) {
                    goto snapshot_fail;
                }
            }
        }
        if (device->output_count > 0) {
            out->outputs = (tact_output_info *)calloc(
                device->output_count, sizeof(*out->outputs));
            if (!out->outputs) goto snapshot_fail;
            for (uint32_t o = 0; o < device->output_count; ++o) {
                const tactus_reg_output *src = &device->outputs[o];
                tact_output_info *dst =
                    (tact_output_info *)&out->outputs[o];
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
                dst->name = dup_string(src->name);
                if (src->name && !dst->name) goto snapshot_fail;
            }
        }
    }
    core_lock_release(core->device_lock);
    return list;

snapshot_fail:
    core_lock_release(core->device_lock);
    tact_unload_devices(list);
    return NULL;
}

void tact_unload_devices(tact_device_list *devices) {
    if (!devices) return;
    if (devices->items) {
        for (uint32_t i = 0; i < devices->count; ++i) {
            tact_device_info *device = &devices->items[i];
            if (device->controls) {
                for (uint32_t c = 0; c < device->control_count; ++c) {
                    free((void *)device->controls[c].name);
                    free((void *)device->controls[c].unit);
                }
                free((void *)device->controls);
            }
            if (device->outputs) {
                for (uint32_t o = 0; o < device->output_count; ++o) {
                    free((void *)device->outputs[o].name);
                }
                free((void *)device->outputs);
            }
            free((void *)device->name);
        }
        free(devices->items);
    }
    free(devices);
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
        if (input->ops && input->ops->flush) input->ops->flush(input);
        /* Publish acceptance before sync_state submits RESYNC frames. */
        input->seen_enter_epoch = enter_epoch;
        if (input->ops && input->ops->sync_state) {
            input->ops->sync_state(input);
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

static void thread_yield(void) {
#ifdef _WIN32
    SwitchToThread();
#else
    sched_yield();
#endif
}

static void core_free_output_command(struct tactus_output_command *cmd) {
    if (!cmd) return;
    free(cmd->data);
    free(cmd);
}

static void core_discard_output_commands(tact *input) {
    if (!input || !input->command_lock) return;
    core_lock_acquire(input->command_lock);
    struct tactus_output_command *cmd = input->command_head;
    input->command_head = NULL;
    input->command_tail = NULL;
    core_lock_release(input->command_lock);
    while (cmd) {
        struct tactus_output_command *next = cmd->next;
        core_free_output_command(cmd);
        cmd = next;
    }
}

static void core_process_commands(tact *input) {
    if (!input || !input->command_lock || !input->ops) return;
    for (;;) {
        core_lock_acquire(input->command_lock);
        struct tactus_output_command *cmd = input->command_head;
        if (cmd) {
            input->command_head = cmd->next;
            if (!input->command_head) input->command_tail = NULL;
        }
        core_lock_release(input->command_lock);
        if (!cmd) break;
        int output_rc = -1;
        switch (cmd->kind) {
            case TACTUS_OUTPUT_COMMAND_SCALAR:
                if (input->ops->output_scalar) {
                    output_rc = input->ops->output_scalar(
                        input, cmd->device_id, cmd->output_id, cmd->value);
                }
                break;
            case TACTUS_OUTPUT_COMMAND_RUMBLE:
                if (input->ops->rumble) {
                    output_rc = input->ops->rumble(
                        input, cmd->device_id, cmd->low, cmd->high,
                        cmd->duration_ms);
                }
                break;
            case TACTUS_OUTPUT_COMMAND_REPORT:
                if (input->ops->output_report) {
                    output_rc = input->ops->output_report(
                        input, cmd->device_id, cmd->output_id,
                        cmd->data, cmd->data_size);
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
        core_free_output_command(cmd);
    }
}

static void append_diagnostics(tact *input, const char *fmt, ...) {
    const size_t used = strlen(input->diagnostics);
    if (used + 1 >= sizeof(input->diagnostics)) return;
    va_list ap;
    va_start(ap, fmt);
    const int written = vsnprintf(
        input->diagnostics + used, sizeof(input->diagnostics) - used,
        fmt, ap);
    va_end(ap);
    if (written < 0) {
        input->diagnostics[used] = '\0';
    }
}

void tactus_core_append_diagnostic(tact *core, const char *line) {
    if (!core || !line || !line[0]) return;
    const size_t used = strlen(core->diagnostics);
    if (used + 1 >= sizeof(core->diagnostics)) return;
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

static void core_default_timestamp_hint(
    tact *input, const tactus_backend_ops *ops) {
    uint32_t source = ops ? ops->default_timestamp_source
                          : TACT_TIMESTAMP_RECEIPT;
    uint32_t resolution = ops ? ops->default_timestamp_resolution_ns : 0;
    if (source > TACT_TIMESTAMP_HARDWARE) source = TACT_TIMESTAMP_RECEIPT;
    tactus_core_set_timestamp_hint(input, source, resolution);
}

static void input_thread_main(tact *input) {
    char err[TACTUS_REASON_CAPACITY];
    int started = 0;
    tact_backend selected = TACT_BACKEND_NONE;
    const tactus_backend_ops *selected_ops = NULL;
    uint32_t failed_attempts = 0;

    for (size_t i = 0; i < input->candidate_count; ++i) {
        const tactus_registry_entry *entry = input->candidate_entries[i];
        const tactus_backend_ops *ops = entry->impl_ops;
        input->current_entry = entry;
        if (!ops) {
            tactus_public_adapter_fill(input, entry, &input->ops_storage);
            ops = &input->ops_storage;
        } else {
            input->public_ops = NULL;
        }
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
            input->backend = NULL;
            core_default_timestamp_hint(input, ops);
            if (ops->start(input, err, sizeof err) == 0) {
                started = 1;
                selected = candidate;
                selected_ops = ops;
                break;
            }
            input->backend = NULL;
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
        atomic_store_explicit(&input->ready, 1, memory_order_release);
        return;
    }

    input->ops = selected_ops;
    input->resolved_backend = selected;
    input->init_ok = 1;
    input->caps.backend = selected;
    input->caps.flags = selected_ops->flags;
    input->caps.backend_name = selected_ops->name;
    input->caps.unavailable_reason = NULL;
    append_diagnostics(
        input, "selected %s",
        selected_ops->name ? selected_ops->name : "unknown");
    atomic_store_explicit(&input->ready, 1, memory_order_release);

    while (!atomic_load_explicit(&input->stop, memory_order_acquire)) {
        core_sync_capture(input);
        core_process_commands(input);
        if (atomic_load_explicit(&input->stop, memory_order_acquire)) break;
        input->ops->wait(input);
    }

    /* Do not free backend state until destroy's final wake has returned. */
    while (!atomic_load_explicit(&input->wake_done, memory_order_acquire)) {
        thread_yield();
    }
    input->ops->stop(input);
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

static void startup_sleep(void) {
#ifdef _WIN32
    Sleep(0);
#else
    const struct timespec ts = { .tv_sec = 0, .tv_nsec = 1000000L };
    nanosleep(&ts, NULL);
#endif
}

/* ------------------------------------------------------------------------- */
/* Backend selection                                                         */
/* ------------------------------------------------------------------------- */

/* Selection consumes tactus_registry_entry descriptors from
 * tactus_registry.c; this file has no per-backend selector switch. */

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

/* tactus_ring carries 64-byte alignment requirements for cache-line-separated
 * producer/consumer state, so the containing allocation must be over-aligned. */
static tact *core_allocate(void) {
    void *memory = NULL;
#ifdef _WIN32
    memory = _aligned_malloc(sizeof(tact), 64);
#else
    if (posix_memalign(&memory, 64, sizeof(tact)) != 0) return NULL;
#endif
    return (tact *)memory;
}

static void core_deallocate(tact *input) {
#ifdef _WIN32
    _aligned_free(input);
#else
    free(input);
#endif
}

static void core_error_set(
    char *error, size_t error_cap, const char *fmt, ...) {
    if (!error || error_cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(error, error_cap, fmt, ap);
    va_end(ap);
}

static int core_validate_request(
    tact_backend requested, const tact_backend *preferred,
    size_t preferred_count, int preferred_mode,
    const tactus_registry_entry *explicit_entry,
    const tactus_registry_entry **resolved_entry,
    int *explicit_single, char *error, size_t error_cap) {
    *explicit_single = !preferred_mode &&
        requested != TACT_BACKEND_AUTO && requested != TACT_BACKEND_NONE;
    *resolved_entry = explicit_entry;

    if (preferred_mode) {
        if (!preferred || preferred_count == 0) {
            core_error_set(
                error, error_cap,
                "preferred backend list is empty or NULL");
            return -1;
        }
        for (size_t i = 0; i < preferred_count; ++i) {
            const tact_backend selector = preferred[i];
            if (!tactus_registry_selector_known(selector) ||
                selector == TACT_BACKEND_NONE ||
                selector == TACT_BACKEND_AUTO ||
                selector == TACT_BACKEND_CUSTOM) {
                core_error_set(
                    error, error_cap,
                    "invalid preferred backend selector %d", (int)selector);
                return -1;
            }
        }
    } else if (*explicit_single) {
        if (requested == TACT_BACKEND_CUSTOM) {
            if (!explicit_entry) {
                core_error_set(
                    error, error_cap,
                    "custom backend requires a registered name");
                return -1;
            }
        } else {
            if (!tactus_registry_selector_known(requested)) {
                core_error_set(
                    error, error_cap,
                    "invalid backend selector %d", (int)requested);
                return -1;
            }
            *resolved_entry = tactus_registry_find_selector(requested);
            if (!*resolved_entry) {
                core_error_set(
                    error, error_cap,
                    "backend '%s' is not compiled for this target",
                    tactus_registry_selector_name(requested));
                return -1;
            }
        }
    }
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
    tact *input, tact_backend requested, const tact_backend *preferred,
    size_t preferred_count, int preferred_mode,
    const tactus_registry_entry *explicit_entry, size_t max_candidates) {
    if (max_candidates == 0) return;
    if (preferred_mode) {
        for (size_t i = 0; i < preferred_count; ++i) {
            const tactus_registry_entry *entry =
                tactus_registry_find_selector(preferred[i]);
            if (!entry) {
                const size_t used = strlen(input->diagnostics);
                if (used + 1 < sizeof(input->diagnostics)) {
                    snprintf(
                        input->diagnostics + used,
                        sizeof(input->diagnostics) - used,
                        "%s: not compiled for this target; ",
                        tactus_registry_selector_name(preferred[i]));
                }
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

static tact *core_create_internal(
    tact_backend requested, const tact_backend *preferred,
    size_t preferred_count, int preferred_mode,
    const tactus_registry_entry *explicit_entry,
    char *error, size_t error_cap) {
    if (error && error_cap > 0) error[0] = '\0';
    int explicit_single = 0;
    const tactus_registry_entry *resolved_entry = NULL;
    if (core_validate_request(
            requested, preferred, preferred_count, preferred_mode,
            explicit_entry, &resolved_entry, &explicit_single,
            error, error_cap) != 0) {
        return NULL;
    }

    tact *input = core_allocate();
    if (!input) {
        core_error_set(error, error_cap, "handle allocation failed");
        return NULL;
    }
    memset(input, 0, sizeof(*input));
    input->compiled_features = tactus_registry_compiled_features();
    input->caps = (tact_capabilities){
        .backend = TACT_BACKEND_NONE,
        .flags = 0,
        .backend_name = "none",
        .unavailable_reason = NULL,
        .compiled_features = input->compiled_features,
    };
    input->requested_backend = requested;
    input->resolved_backend = TACT_BACKEND_NONE;
    tactus_ring_init(&input->ring);
    atomic_init(&input->output_attempts, 0);
    atomic_init(&input->output_failures, 0);
    atomic_init(&input->last_output_error, 0);
    tactus_core_set_timestamp_hint(input, TACT_TIMESTAMP_RECEIPT, 0);
    atomic_init(&input->capture_state, 0);
    atomic_init(&input->release_epoch, 0);
    atomic_init(&input->enter_epoch, 0);
    atomic_init(&input->stop, 0);
    atomic_init(&input->ready, 0);
    atomic_init(&input->wake_done, 0);
    atomic_init(&input->started, 0);

    const char *failure = NULL;
    input->device_lock = calloc(1, sizeof(tactus_core_lock));
    if (!input->device_lock) {
        failure = "device lock allocation failed";
        goto fail;
    }
    core_lock_init(input->device_lock);
    input->command_lock = calloc(1, sizeof(tactus_core_lock));
    if (!input->command_lock) {
        failure = "command lock allocation failed";
        goto fail;
    }
    core_lock_init(input->command_lock);

    const size_t max_candidates = core_max_candidates(
        requested, preferred_count, preferred_mode);
    if (max_candidates > 0) {
        input->candidate_entries = (const tactus_registry_entry **)calloc(
            max_candidates, sizeof(*input->candidate_entries));
        if (!input->candidate_entries) {
            failure = "candidate allocation failed";
            goto fail;
        }
    }
    core_build_candidates(
        input, requested, preferred, preferred_count, preferred_mode,
        resolved_entry, max_candidates);

    if (input->candidate_count == 0) {
        if (requested == TACT_BACKEND_NONE) {
            core_record_unavailable(
                input, "raw input disabled (TACT_BACKEND_NONE requested)");
        } else if (preferred_mode && input->diagnostics[0]) {
            char reason[TACTUS_REASON_CAPACITY];
            snprintf(
                reason, sizeof reason,
                "no preferred backend available: %s", input->diagnostics);
            core_record_unavailable(input, reason);
        } else {
            core_record_unavailable(
                input, "no raw input backend compiled for this target");
        }
        return input;
    }

#ifdef _WIN32
    input->thread = CreateThread(NULL, 0, input_thread_proc, input, 0, NULL);
    if (!input->thread) {
        core_record_unavailable(input, "failed to start input thread");
        if (explicit_single) {
            core_error_set(error, error_cap, "failed to start input thread");
            tact_destroy(input);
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
        if (explicit_single) {
            core_error_set(error, error_cap, "%s", reason);
            tact_destroy(input);
            return NULL;
        }
        return input;
    }
    input->thread_started = 1;
#endif

    while (!atomic_load_explicit(&input->ready, memory_order_acquire)) {
        startup_sleep();
    }
    if (explicit_single && !input->init_ok) {
        core_error_set(
            error, error_cap, "%s",
            input->caps.unavailable_reason ? input->caps.unavailable_reason
                                           : "backend initialization failed");
        tact_destroy(input);
        return NULL;
    }
    return input;

fail:
    core_error_set(error, error_cap, "%s", failure);
    tact_destroy(input);
    return NULL;
}

tact *tact_create(tact_backend requested) {
    return core_create_internal(
        requested, NULL, 0, 0, NULL, NULL, 0);
}

tact *tact_create_ex(
    tact_backend requested, char *error, size_t error_cap) {
    return core_create_internal(
        requested, NULL, 0, 0, NULL, error, error_cap);
}

tact *tact_create_preferred(
    const tact_backend *candidates, size_t count) {
    return core_create_internal(
        TACT_BACKEND_AUTO, candidates, count, 1, NULL, NULL, 0);
}

tact *tact_create_preferred_ex(
    const tact_backend *candidates, size_t count,
    char *error, size_t error_cap) {
    return core_create_internal(
        TACT_BACKEND_AUTO, candidates, count, 1, NULL, error, error_cap);
}

tact *tact_create_registered(
    const char *name, char *error, size_t error_cap) {
    if (error && error_cap > 0) error[0] = '\0';
    if (!name || !name[0]) {
        core_error_set(error, error_cap, "backend name is NULL or empty");
        return NULL;
    }
    const tactus_registry_entry *entry = tactus_registry_find_name(name);
    if (!entry || entry->selector != TACT_BACKEND_CUSTOM) {
        core_error_set(
            error, error_cap, "backend '%s' is not registered", name);
        return NULL;
    }
    char local_error[TACTUS_REASON_CAPACITY];
    local_error[0] = '\0';
    tact *input = core_create_internal(
        TACT_BACKEND_CUSTOM, NULL, 0, 0, entry,
        local_error, sizeof local_error);
    if (!input) {
        core_error_set(
            error, error_cap, "%s",
            local_error[0] ? local_error : "custom backend initialization failed");
        return NULL;
    }
    if (!input->init_ok) {
        core_error_set(
            error, error_cap, "%s",
            input->caps.unavailable_reason ? input->caps.unavailable_reason
                                           : "custom backend initialization failed");
        tact_destroy(input);
        return NULL;
    }
    return input;
}

void tact_destroy(tact *input) {
    if (!input) return;

    atomic_store_explicit(&input->stop, 1, memory_order_release);
    if (input->ops && input->init_ok) {
        input->ops->wake(input);
        atomic_store_explicit(&input->wake_done, 1, memory_order_release);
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

    if (input->device_lock) {
        core_lock_acquire(input->device_lock);
        for (size_t i = 0; i < input->device_count; ++i) {
            free_device_token(input->devices[i]);
        }
        input->device_count = 0;
        core_lock_release(input->device_lock);
        core_lock_destroy(input->device_lock);
        free(input->device_lock);
    }
    if (input->command_lock) {
        core_discard_output_commands(input);
        core_lock_destroy(input->command_lock);
        free(input->command_lock);
    }
    free(input->candidate_entries);
    free(input->devices);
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

static uint32_t core_device_features_locked(const tact *input) {
    uint32_t mask = 0;
    for (size_t i = 0; i < input->device_count; ++i) {
        const tactus_device_token *device = input->devices[i];
        uint32_t features = device_base_features(
            device->class_flags, device->max_contacts,
            device->output_count);
        for (uint32_t o = 0; o < device->output_count; ++o) {
            features |= output_kind_feature(device->outputs[o].kind);
        }
        mask |= features;
    }
    return mask;
}

int tact_features_get(
    const tact *input, uint32_t features, tact_feature_status *out) {
    if (!input || !out) return -1;
    memset(out, 0, sizeof(*out));
    out->compiled = tactus_registry_compiled_features();
    out->available = input->caps.flags;
    if (input->device_lock) {
        tact *mutable_input = (tact *)input;
        core_lock_acquire(mutable_input->device_lock);
        out->device_features = core_device_features_locked(input);
        core_lock_release(mutable_input->device_lock);
    }
    const uint32_t missing = features & ~out->available;
    if (missing != 0) {
        if (input->caps.backend == TACT_BACKEND_NONE &&
            input->caps.unavailable_reason) {
            out->unavailable_reason = input->caps.unavailable_reason;
        } else {
            out->unavailable_reason =
                "requested feature is not supported by the selected backend";
        }
    }
    return 0;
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
        input->ops->wake(input);
    }
    return 0;
}

size_t tact_drain(tact *input, tact_event *out, size_t capacity) {
    if (!input || !out || capacity == 0) return 0;
    return tactus_ring_drain(&input->ring, out, capacity);
}

size_t tact_drain_timed(
    tact *input, tact_event *out, tact_event_time *time, size_t capacity) {
    if (!input || !out || !time || capacity == 0) return 0;
    return tactus_ring_drain_timed(&input->ring, out, time, capacity);
}

uint64_t tact_dropped_count(const tact *input) {
    if (!input) return 0;
    return tactus_ring_dropped(&input->ring);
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

int tact_backend_info_get(const tact *input, tact_backend_info *out) {
    if (!input || !out) return -1;
    memset(out, 0, sizeof(*out));
    out->requested = input->requested_backend;
    out->backend = input->caps.backend;
    out->flags = input->caps.flags;
    out->backend_name = input->caps.backend_name ?
        input->caps.backend_name : "none";
    out->unavailable_reason = input->caps.backend == TACT_BACKEND_NONE ?
        (input->caps.unavailable_reason ?
            input->caps.unavailable_reason : input->reason) : NULL;
    out->timestamp_source = atomic_load_explicit(
        &input->timestamp_source, memory_order_relaxed);
    out->timestamp_resolution_ns = atomic_load_explicit(
        &input->timestamp_resolution_ns, memory_order_relaxed);
    out->fallback_attempts = input->fallback_attempts;
    out->diagnostics = input->diagnostics;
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
    tact *input, struct tactus_output_command *cmd) {
    if (!input || !cmd || !input->command_lock || !input->ops) return -1;
    if (!atomic_load_explicit(&input->ready, memory_order_acquire) ||
        !input->init_ok) {
        return -1;
    }
    core_lock_acquire(input->command_lock);
    cmd->next = NULL;
    if (input->command_tail) {
        input->command_tail->next = cmd;
    } else {
        input->command_head = cmd;
    }
    input->command_tail = cmd;
    core_lock_release(input->command_lock);
    input->ops->wake(input);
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

    struct tactus_output_command *cmd =
        (struct tactus_output_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TACTUS_OUTPUT_COMMAND_SCALAR;
    cmd->device_id = device_id;
    cmd->output_id = output_id;
    cmd->value = value;
    return core_enqueue_output_command(input, cmd);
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

    struct tactus_output_command *cmd =
        (struct tactus_output_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->kind = TACTUS_OUTPUT_COMMAND_RUMBLE;
    cmd->device_id = device_id;
    cmd->low = low;
    cmd->high = high;
    cmd->duration_ms = duration_ms;
    return core_enqueue_output_command(input, cmd);
}

int tact_send_output_report(
    tact *input, uint32_t device_id, uint32_t output_id,
    const void *data, size_t size) {
    if (!input || !input->device_lock || !input->ops ||
        !input->ops->output_report || !data || size == 0) {
        return -1;
    }
    core_lock_acquire(input->device_lock);
    tactus_device_token *device = core_find_device_locked(input, device_id);
    tactus_reg_output *output = core_find_output_locked(device, output_id);
    if (!output ||
        (output->kind != TACT_OUTPUT_KIND_FEATURE_REPORT &&
         output->kind != TACT_OUTPUT_KIND_OUTPUT_REPORT) ||
        (output->report_size != 0 && size != output->report_size)) {
        core_lock_release(input->device_lock);
        return -1;
    }
    core_lock_release(input->device_lock);

    struct tactus_output_command *cmd =
        (struct tactus_output_command *)calloc(1, sizeof(*cmd));
    if (!cmd) return -1;
    cmd->data = (uint8_t *)malloc(size);
    if (!cmd->data) {
        free(cmd);
        return -1;
    }
    memcpy(cmd->data, data, size);
    cmd->data_size = size;
    cmd->kind = TACTUS_OUTPUT_COMMAND_REPORT;
    cmd->device_id = device_id;
    cmd->output_id = output_id;
    return core_enqueue_output_command(input, cmd);
}
