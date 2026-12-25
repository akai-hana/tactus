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

static _Atomic int test_clock_active;
static _Atomic uint64_t test_clock_ns;

void tactus_test_clock_set(uint64_t ns) {
    atomic_store_explicit(&test_clock_ns, ns, memory_order_release);
    atomic_store_explicit(&test_clock_active, 1, memory_order_release);
}

void tactus_test_clock_clear(void) {
    atomic_store_explicit(&test_clock_active, 0, memory_order_release);
}

uint64_t tactus_now_ns(void) {
    if (atomic_load_explicit(&test_clock_active, memory_order_acquire)) {
        return atomic_load_explicit(&test_clock_ns, memory_order_acquire);
    }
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

void tactus_ring_init(tactus_ring *ring) {
    atomic_init(&ring->head, 0);
    atomic_init(&ring->tail, 0);
    atomic_init(&ring->dropped, 0);
    for (size_t i = 0; i < TACTUS_RING_CAPACITY; ++i) {
        atomic_init(&ring->slots[i].stamp, 0);
    }
}

static int ring_push_classified(
    tactus_ring *ring, const tactus_event *event, int critical) {
    const uint64_t head =
        atomic_load_explicit(&ring->head, memory_order_relaxed);
    const uint64_t tail =
        atomic_load_explicit(&ring->tail, memory_order_acquire);
    const uint64_t limit =
        critical ? TACTUS_RING_CAPACITY : TACTUS_RING_ORDINARY_LIMIT;

    if (head - tail >= limit) {
        atomic_fetch_add_explicit(&ring->dropped, 1, memory_order_relaxed);
        return 0;
    }

    tactus_ring_slot *slot = &ring->slots[head & TACTUS_RING_MASK];
    slot->event = *event;
    atomic_store_explicit(&slot->stamp, head + 1, memory_order_release);
    atomic_store_explicit(&ring->head, head + 1, memory_order_release);
    return 1;
}

int tactus_ring_push(tactus_ring *ring, const tactus_event *event) {
    return ring_push_classified(ring, event, 0);
}

int tactus_ring_push_critical(tactus_ring *ring, const tactus_event *event) {
    return ring_push_classified(ring, event, 1);
}

size_t tactus_ring_drain(tactus_ring *ring, tactus_event *out, size_t capacity) {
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
        out[count++] = slot->event;
        ++tail;
    }
    if (tail != start_tail) {
        atomic_store_explicit(&ring->tail, tail, memory_order_release);
    }
    return count;
}

uint64_t tactus_ring_dropped(const tactus_ring *ring) {
    return atomic_load_explicit(&ring->dropped, memory_order_relaxed);
}

/* ------------------------------------------------------------------------- */
/* Device registry and snapshots                                             */
/* ------------------------------------------------------------------------- */

typedef struct tactus_reg_control {
    uint32_t id;
    tactus_control_kind kind;
    uint32_t static_flags;
    tactus_control_role role;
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

struct tactus_device_token {
    tactus *owner;
    uint32_t id;
    uint32_t class_flags;
    uint32_t vendor_id;
    uint32_t product_id;
    uint32_t bus;
    char *name;
    uint32_t control_count;
    tactus_reg_control *controls;
    uint32_t next_frame;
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
    free(device->name);
    free(device);
}

static tactus_device_token *copy_device_desc(
    tactus *owner, const tactus_device_desc *desc) {
    if (!desc) return NULL;
    if (desc->control_count > 0 && !desc->controls) return NULL;

    tactus_device_token *device =
        (tactus_device_token *)calloc(1, sizeof(*device));
    if (!device) return NULL;

    device->owner = owner;
    device->class_flags = desc->class_flags;
    device->vendor_id = desc->vendor_id;
    device->product_id = desc->product_id;
    device->bus = desc->bus;
    device->control_count = desc->control_count;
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
            src->flags & (uint32_t)TACTUS_CONTROL_FLAG_BIPOLAR;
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
    return device;
}

static int core_is_active(const tactus *input) {
    const uint32_t state =
        atomic_load_explicit(&input->capture_state, memory_order_acquire);
    return (state & 3u) == 3u;
}

static int core_accepting_input(const tactus *input) {
    if (!core_is_active(input)) return 0;
    const uint64_t enter_epoch =
        atomic_load_explicit(&input->enter_epoch, memory_order_acquire);
    const uint64_t release_epoch =
        atomic_load_explicit(&input->release_epoch, memory_order_acquire);
    return enter_epoch == input->seen_enter_epoch &&
        release_epoch == input->seen_release_epoch;
}

static void ring_emit(tactus *core, const tactus_event *event) {
    const int critical =
        event->type == TACTUS_EVENT_DEVICE_ADDED ||
        event->type == TACTUS_EVENT_DEVICE_REMOVED ||
        (event->flags &
         (TACTUS_EVENT_FLAG_SYNTHETIC | TACTUS_EVENT_FLAG_RESYNC)) != 0;
    if (critical) {
        tactus_ring_push_critical(&core->ring, event);
    } else {
        tactus_ring_push(&core->ring, event);
    }
}

static int32_t ephemeral_neutral(const tactus_reg_control *control) {
    switch (control->kind) {
        case TACTUS_CONTROL_KIND_BUTTON:
        case TACTUS_CONTROL_KIND_HAT:
            return 0;
        case TACTUS_CONTROL_KIND_ABSOLUTE_AXIS:
            return control->neutral_value;
        default:
            return 0;
    }
}

static int control_needs_neutralization(const tactus_reg_control *control) {
    if (control->kind == TACTUS_CONTROL_KIND_BUTTON ||
        control->kind == TACTUS_CONTROL_KIND_HAT ||
        control->kind == TACTUS_CONTROL_KIND_ABSOLUTE_AXIS) {
        return control->value_valid &&
               control->value != ephemeral_neutral(control);
    }
    return 0;
}

/* Caller holds device_lock. */
static void neutralize_device_locked(
    tactus *core, tactus_device_token *device, uint64_t timestamp,
    uint32_t flags) {
    for (uint32_t i = 0; i < device->control_count; ++i) {
        tactus_reg_control *control = &device->controls[i];
        if (!control_needs_neutralization(control)) continue;
        const int32_t neutral = ephemeral_neutral(control);
        control->value = neutral;
        control->value_valid = 1;

        const tactus_event event = {
            .timestamp_ns = timestamp,
            .type = (control->kind == TACTUS_CONTROL_KIND_ABSOLUTE_AXIS)
                ? (uint32_t)TACTUS_EVENT_AXIS
                : (uint32_t)TACTUS_EVENT_CONTROL,
            .flags = flags | TACTUS_EVENT_FLAG_SYNTHETIC,
            .device_id = device->id,
            .control_id = control->id,
            .role = control->role,
            .value = neutral,
            .frame = 0,
        };
        tactus_ring_push_critical(&core->ring, &event);
    }
}

static void neutralize_all_devices(tactus *core) {
    const uint64_t timestamp = tactus_now_ns();
    core_lock_acquire(core->device_lock);
    for (size_t i = 0; i < core->device_count; ++i) {
        neutralize_device_locked(
            core, core->devices[i], timestamp, TACTUS_EVENT_FLAG_SYNTHETIC);
    }
    core_lock_release(core->device_lock);
}

tactus_device_token *tactus_core_register_device_deferred(
    tactus *core, const tactus_device_desc *desc) {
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
    tactus *core, tactus_device_token *device) {
    if (!core || !device) return;
    const tactus_event added = {
        .timestamp_ns = tactus_now_ns(),
        .type = TACTUS_EVENT_DEVICE_ADDED,
        .flags = 0,
        .device_id = device->id,
        .control_id = 0,
        .role = TACTUS_ROLE_NONE,
        .value = 0,
        .frame = 0,
    };
    ring_emit(core, &added);
}

tactus_device_token *tactus_core_register_device(
    tactus *core, const tactus_device_desc *desc) {
    tactus_device_token *device = tactus_core_register_device_deferred(core, desc);
    if (device) tactus_core_publish_device_added(core, device);
    return device;
}

int tactus_core_discard_device(
    tactus *core, tactus_device_token *device) {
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
    tactus *core, tactus_device_token *device) {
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
            core, device, tactus_now_ns(), TACTUS_EVENT_FLAG_SYNTHETIC);
    }

    const uint32_t device_id = device->id;
    for (size_t i = index + 1; i < core->device_count; ++i) {
        core->devices[i - 1] = core->devices[i];
    }
    --core->device_count;
    core_lock_release(core->device_lock);

    const tactus_event removed = {
        .timestamp_ns = tactus_now_ns(),
        .type = TACTUS_EVENT_DEVICE_REMOVED,
        .flags = 0,
        .device_id = device_id,
        .control_id = 0,
        .role = TACTUS_ROLE_NONE,
        .value = 0,
        .frame = 0,
    };
    ring_emit(core, &removed);
    free_device_token(device);
    return 0;
}

uint32_t tactus_core_device_id(const tactus_device_token *device) {
    return device ? device->id : 0;
}

static int32_t normalize_control_value(
    const tactus_reg_control *control, int32_t value) {
    switch (control->kind) {
        case TACTUS_CONTROL_KIND_BUTTON:
        case TACTUS_CONTROL_KIND_SWITCH:
            return value != 0 ? 1 : 0;
        case TACTUS_CONTROL_KIND_HAT:
            if (value < 0) return 0;
            if (value > 8) return 8;
            return value;
        case TACTUS_CONTROL_KIND_ABSOLUTE_AXIS:
            if (control->min_value < control->max_value) {
                if (value < control->min_value) return control->min_value;
                if (value > control->max_value) return control->max_value;
            }
            return value;
        case TACTUS_CONTROL_KIND_RELATIVE_AXIS:
        default:
            return value;
    }
}

void tactus_core_submit_frame(
    tactus *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_frame_entry *entries,
    size_t count) {
    if (!core || !device || device->owner != core) return;
    if (!entries || count == 0) return;
    if (!core_accepting_input(core)) return;
    if (timestamp_ns == 0) timestamp_ns = tactus_now_ns();

    /* Input-thread owned unless the caller supplies an explicit frame. */
    if (frame == 0) {
        uint32_t next = device->next_frame + 1;
        if (next == 0) next = 1;
        device->next_frame = next;
        frame = next;
    } else {
        device->next_frame = frame;
    }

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

        if (control->kind != TACTUS_CONTROL_KIND_RELATIVE_AXIS) {
            control->value = value;
            control->value_valid = 1;
        }

        uint32_t flags = entry->flags;
        if (flags & TACTUS_EVENT_FLAG_RESYNC) {
            flags |= TACTUS_EVENT_FLAG_SYNTHETIC;
        }
        const tactus_event event = {
            .timestamp_ns = timestamp_ns,
            .type =
                (control->kind == TACTUS_CONTROL_KIND_RELATIVE_AXIS ||
                 control->kind == TACTUS_CONTROL_KIND_ABSOLUTE_AXIS)
                    ? (uint32_t)TACTUS_EVENT_AXIS
                    : (uint32_t)TACTUS_EVENT_CONTROL,
            .flags = flags,
            .device_id = device->id,
            .control_id = control->id,
            .role = control->role,
            .value = value,
            .frame = frame,
        };
        ring_emit(core, &event);
    }
    core_lock_release(core->device_lock);
}

tactus_device_list *tactus_load_devices(const tactus *input) {
    if (!input || !input->device_lock) return NULL;

    tactus_device_list *list =
        (tactus_device_list *)calloc(1, sizeof(*list));
    if (!list) return NULL;

    tactus *core = (tactus *)input;
    core_lock_acquire(core->device_lock);
    const uint32_t count = (uint32_t)core->device_count;
    if (count == 0) {
        core_lock_release(core->device_lock);
        return list;
    }
    list->items =
        (tactus_device_info *)calloc(count, sizeof(*list->items));
    if (!list->items) {
        core_lock_release(core->device_lock);
        free(list);
        return NULL;
    }
    list->count = count;

    for (uint32_t i = 0; i < count; ++i) {
        const tactus_device_token *device = core->devices[i];
        tactus_device_info *out = &list->items[i];
        out->id = device->id;
        out->class_flags = device->class_flags;
        out->vendor_id = device->vendor_id;
        out->product_id = device->product_id;
        out->bus = device->bus;
        out->control_count = device->control_count;
        out->name = dup_string(device->name);
        if (device->name && !out->name) goto snapshot_fail;

        if (device->control_count > 0) {
            out->controls = (tactus_control_info *)calloc(
                device->control_count, sizeof(*out->controls));
            if (!out->controls) goto snapshot_fail;
            for (uint32_t c = 0; c < device->control_count; ++c) {
                const tactus_reg_control *src = &device->controls[c];
                tactus_control_info *dst =
                    (tactus_control_info *)&out->controls[c];
                dst->id = src->id;
                dst->kind = src->kind;
                dst->flags = src->static_flags |
                    (src->value_valid ? TACTUS_CONTROL_FLAG_VALUE_VALID : 0u);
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
    }
    core_lock_release(core->device_lock);
    return list;

snapshot_fail:
    core_lock_release(core->device_lock);
    tactus_unload_devices(list);
    return NULL;
}

void tactus_unload_devices(tactus_device_list *devices) {
    if (!devices) return;
    if (devices->items) {
        for (uint32_t i = 0; i < devices->count; ++i) {
            tactus_device_info *device = &devices->items[i];
            if (device->controls) {
                for (uint32_t c = 0; c < device->control_count; ++c) {
                    free((void *)device->controls[c].name);
                    free((void *)device->controls[c].unit);
                }
                free((void *)device->controls);
            }
            free((void *)device->name);
        }
        free(devices->items);
    }
    free(devices);
}

const tactus_device_info *tactus_find_device(
    const tactus_device_list *devices, uint32_t device_id) {
    if (!devices || device_id == 0) return NULL;
    for (uint32_t i = 0; i < devices->count; ++i) {
        if (devices->items[i].id == device_id) return &devices->items[i];
    }
    return NULL;
}

const tactus_control_info *tactus_find_control(
    const tactus_device_info *device, uint32_t control_id) {
    if (!device || control_id == 0 || !device->controls) return NULL;
    for (uint32_t i = 0; i < device->control_count; ++i) {
        if (device->controls[i].id == control_id) {
            return &device->controls[i];
        }
    }
    return NULL;
}

const tactus_control_info *tactus_find_control_by_role(
    const tactus_device_info *device, tactus_control_role role) {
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

static void core_sync_capture(tactus *input) {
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

int tactus_internal_stopping(const tactus *input) {
    return input && atomic_load_explicit(&input->stop, memory_order_acquire);
}

/* ------------------------------------------------------------------------- */
/* Input thread lifecycle                                                    */
/* ------------------------------------------------------------------------- */

static void core_record_unavailable(tactus *input, const char *reason) {
    input->caps.backend = TACTUS_BACKEND_NONE;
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

static void input_thread_main(tactus *input) {
    char err[TACTUS_REASON_CAPACITY];
    err[0] = '\0';

    if (!input->ops || input->ops->start(input, err, sizeof err) != 0) {
        input->init_ok = 0;
        core_record_unavailable(
            input, err[0] ? err : "backend initialization failed");
        atomic_store_explicit(&input->ready, 1, memory_order_release);
        return;
    }

    input->init_ok = 1;
    input->caps.backend = input->resolved_backend;
    input->caps.flags = input->ops->flags;
    input->caps.backend_name = input->ops->name;
    input->caps.unavailable_reason = NULL;
    atomic_store_explicit(&input->ready, 1, memory_order_release);

    while (!atomic_load_explicit(&input->stop, memory_order_acquire)) {
        core_sync_capture(input);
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
    input_thread_main((tactus *)arg);
    return 0;
}
#else
static void *input_thread_proc(void *arg) {
    input_thread_main((tactus *)arg);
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

static const tactus_backend_ops *find_explicit_backend(
    tactus_backend requested,
    tactus_backend *resolved,
    int *supported) {
    *supported = 1;
    *resolved = requested;
    switch (requested) {
        case TACTUS_BACKEND_FAKE:
            return &tactus_fake_ops;
#ifdef TACTUS_HAS_X11
        case TACTUS_BACKEND_X11_XI2:
            return &tactus_x11_ops;
#else
        case TACTUS_BACKEND_X11_XI2:
            *supported = 0;
            return NULL;
#endif
#ifdef TACTUS_HAS_EVDEV
        case TACTUS_BACKEND_EVDEV:
            return &tactus_evdev_ops;
#else
        case TACTUS_BACKEND_EVDEV:
            *supported = 0;
            return NULL;
#endif
#ifdef TACTUS_HAS_WIN32
        case TACTUS_BACKEND_WIN32:
            return &tactus_win32_ops;
#else
        case TACTUS_BACKEND_WIN32:
            *supported = 0;
            return NULL;
#endif
#ifdef TACTUS_HAS_MACOS
        case TACTUS_BACKEND_MACOS_HID:
            return &tactus_macos_ops;
#else
        case TACTUS_BACKEND_MACOS_HID:
            *supported = 0;
            return NULL;
#endif
#ifdef TACTUS_HAS_WAYLAND
        case TACTUS_BACKEND_WAYLAND:
            return &tactus_wayland_ops;
#else
        case TACTUS_BACKEND_WAYLAND:
            *supported = 0;
            return NULL;
#endif
        default:
            *supported = 0;
            return NULL;
    }
}

#if !defined(TACTUS_HAS_MACOS) && !defined(TACTUS_HAS_WIN32) && \
    (defined(TACTUS_HAS_WAYLAND) || defined(TACTUS_HAS_X11))
static int env_is_set(const char *name) {
    const char *value = getenv(name);
    return value != NULL && value[0] != '\0';
}
#endif

static const tactus_backend_ops *find_auto_backend(tactus_backend *resolved) {
#if defined(TACTUS_HAS_MACOS)
    *resolved = TACTUS_BACKEND_MACOS_HID;
    return &tactus_macos_ops;
#elif defined(TACTUS_HAS_WIN32)
    *resolved = TACTUS_BACKEND_WIN32;
    return &tactus_win32_ops;
#else
    /* On Linux/Unix prefer the backend matching the active display server.
     * Wayland sessions often also export DISPLAY for XWayland, so check
     * WAYLAND_DISPLAY first. Fall back to evdev on console/headless systems. */
#if defined(TACTUS_HAS_WAYLAND)
    if (env_is_set("WAYLAND_DISPLAY")) {
        *resolved = TACTUS_BACKEND_WAYLAND;
        return &tactus_wayland_ops;
    }
#endif
#if defined(TACTUS_HAS_X11)
    if (env_is_set("DISPLAY")) {
        *resolved = TACTUS_BACKEND_X11_XI2;
        return &tactus_x11_ops;
    }
#endif
#if defined(TACTUS_HAS_EVDEV)
    *resolved = TACTUS_BACKEND_EVDEV;
    return &tactus_evdev_ops;
#elif defined(TACTUS_HAS_WAYLAND)
    *resolved = TACTUS_BACKEND_WAYLAND;
    return &tactus_wayland_ops;
#elif defined(TACTUS_HAS_X11)
    *resolved = TACTUS_BACKEND_X11_XI2;
    return &tactus_x11_ops;
#else
    (void)resolved;
    return NULL;
#endif
#endif
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

/* tactus_ring carries 64-byte alignment requirements for cache-line-separated
 * producer/consumer state, so the containing allocation must be over-aligned. */
static tactus *core_allocate(void) {
    void *memory = NULL;
#ifdef _WIN32
    memory = _aligned_malloc(sizeof(tactus), 64);
#else
    if (posix_memalign(&memory, 64, sizeof(tactus)) != 0) return NULL;
#endif
    return (tactus *)memory;
}

static void core_deallocate(tactus *input) {
#ifdef _WIN32
    _aligned_free(input);
#else
    free(input);
#endif
}

tactus *tactus_create(tactus_backend requested) {
    const tactus_backend_ops *ops = NULL;
    tactus_backend resolved = TACTUS_BACKEND_NONE;

    if (requested == TACTUS_BACKEND_AUTO) {
        ops = find_auto_backend(&resolved);
    } else if (requested != TACTUS_BACKEND_NONE) {
        int supported = 0;
        ops = find_explicit_backend(requested, &resolved, &supported);
        if (!supported) return NULL;
    }

    tactus *input = core_allocate();
    if (!input) return NULL;
    memset(input, 0, sizeof(*input));

    input->caps = (tactus_capabilities){
        .backend = TACTUS_BACKEND_NONE,
        .flags = 0,
        .backend_name = "none",
        .unavailable_reason = NULL,
    };
    input->reason[0] = '\0';
    input->ops = ops;
    input->backend = NULL;
    input->resolved_backend = resolved;
    tactus_ring_init(&input->ring);

    input->device_lock = calloc(1, sizeof(tactus_core_lock));
    if (!input->device_lock) {
        core_deallocate(input);
        return NULL;
    }
    core_lock_init(input->device_lock);
    input->devices = NULL;
    input->device_count = 0;
    input->device_capacity = 0;
    input->next_device_id = 0;

    atomic_init(&input->capture_state, 0);
    atomic_init(&input->release_epoch, 0);
    atomic_init(&input->enter_epoch, 0);

    input->last_active = 0;
    input->seen_release_epoch = 0;
    input->seen_enter_epoch = 0;

    atomic_init(&input->stop, 0);
    atomic_init(&input->ready, 0);
    atomic_init(&input->wake_done, 0);
    atomic_init(&input->started, 0);
    input->init_ok = 0;

#ifdef _WIN32
    input->thread = NULL;
#else
    input->thread_started = 0;
#endif

    if (!ops) {
        core_record_unavailable(
            input,
            requested == TACTUS_BACKEND_NONE
                ? "raw input disabled (TACTUS_BACKEND_NONE requested)"
                : "no raw input backend compiled for this target");
        return input;
    }

#ifdef _WIN32
    input->thread = CreateThread(NULL, 0, input_thread_proc, input, 0, NULL);
    if (!input->thread) {
        input->ops = NULL;
        core_record_unavailable(input, "failed to start input thread");
        return input;
    }
#else
    const int rc = pthread_create(&input->thread, NULL, input_thread_proc, input);
    if (rc != 0) {
        input->ops = NULL;
        char reason[64];
        snprintf(reason, sizeof reason, "failed to start input thread (%d)", rc);
        core_record_unavailable(input, reason);
        return input;
    }
    input->thread_started = 1;
#endif

    while (!atomic_load_explicit(&input->ready, memory_order_acquire)) {
        startup_sleep();
    }
    return input;
}

void tactus_destroy(tactus *input) {
    if (!input) return;

    atomic_store_explicit(&input->stop, 1, memory_order_release);
    if (input->ops && input->init_ok) {
        input->ops->wake(input);
        atomic_store_explicit(&input->wake_done, 1, memory_order_release);
    }
    if (input->ops) {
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
            free_device_token(input->devices[i]);
        }
        input->device_count = 0;
        core_lock_release(input->device_lock);
        core_lock_destroy(input->device_lock);
        free(input->device_lock);
    }
    free(input->devices);
    core_deallocate(input);
}

const tactus_capabilities *tactus_capabilities_get(const tactus *input) {
    return input ? &input->caps : NULL;
}

int tactus_set_capture(tactus *input, int focused, int captured) {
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

size_t tactus_drain(tactus *input, tactus_event *out, size_t capacity) {
    if (!input || !out || capacity == 0) return 0;
    return tactus_ring_drain(&input->ring, out, capacity);
}

uint64_t tactus_dropped_count(const tactus *input) {
    if (!input) return 0;
    return tactus_ring_dropped(&input->ring);
}
