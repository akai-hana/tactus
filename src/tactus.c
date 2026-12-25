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

typedef struct tactus_reg_output {
    uint32_t id;
    tactus_output_kind kind;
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
    tactus *owner;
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
    tactus *owner, const tactus_device_desc *desc) {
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
    for (uint32_t i = 0; i < TACTUS_MAX_CONTACTS; ++i) {
        tactus_reg_contact *contact = &device->contacts[i];
        if (!contact->active) continue;
        const tactus_event event = {
            .timestamp_ns = timestamp,
            .type = TACTUS_EVENT_CONTACT,
            .flags = flags | TACTUS_EVENT_FLAG_SYNTHETIC,
            .device_id = device->id,
            .data.contact = {
                .contact_id = contact->id,
                .phase = TACTUS_CONTACT_PHASE_CANCEL,
                .tool = (tactus_contact_tool)contact->tool,
                .x = contact->x,
                .y = contact->y,
                .pressure = contact->pressure,
                .tilt_x = contact->tilt_x,
                .tilt_y = contact->tilt_y,
            },
        };
        tactus_ring_push_critical(&core->ring, &event);
        contact->active = 0;
    }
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

void tactus_core_submit_contact(
    tactus *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_contact_event *contact) {
    if (!core || !device || device->owner != core || !contact) return;
    if (contact->phase < TACTUS_CONTACT_PHASE_BEGIN ||
        contact->phase > TACTUS_CONTACT_PHASE_CANCEL) {
        return;
    }
    if (!core_accepting_input(core)) return;
    if (timestamp_ns == 0) timestamp_ns = tactus_now_ns();

    const int32_t x = core_clamp_axis(
        contact->x, 0, TACTUS_AXIS_FULL_SCALE);
    const int32_t y = core_clamp_axis(
        contact->y, 0, TACTUS_AXIS_FULL_SCALE);
    const int32_t pressure = core_clamp_axis(
        contact->pressure, 0, TACTUS_AXIS_FULL_SCALE);
    const int32_t tilt_x = core_clamp_axis(
        contact->tilt_x, -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE);
    const int32_t tilt_y = core_clamp_axis(
        contact->tilt_y, -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE);

    const uint32_t limit = device->max_contacts;
    tactus_reg_contact *slot = NULL;
    for (uint32_t i = 0; i < limit && i < TACTUS_MAX_CONTACTS; ++i) {
        if (device->contacts[i].active &&
            device->contacts[i].id == contact->contact_id) {
            slot = &device->contacts[i];
            break;
        }
    }
    if (!slot && contact->phase == TACTUS_CONTACT_PHASE_BEGIN) {
        for (uint32_t i = 0; i < limit && i < TACTUS_MAX_CONTACTS; ++i) {
            if (!device->contacts[i].active) {
                slot = &device->contacts[i];
                break;
            }
        }
    }
    if (!slot) return;

    if (contact->phase == TACTUS_CONTACT_PHASE_BEGIN &&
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

    tactus_contact_event normalized = *contact;
    normalized.x = x;
    normalized.y = y;
    normalized.pressure = pressure;
    normalized.tilt_x = tilt_x;
    normalized.tilt_y = tilt_y;

    const tactus_event event = {
        .timestamp_ns = timestamp_ns,
        .type = TACTUS_EVENT_CONTACT,
        .flags = 0,
        .device_id = device->id,
        .frame = core_assign_frame(device, frame),
        .data.contact = normalized,
    };
    ring_emit(core, &event);

    if (contact->phase == TACTUS_CONTACT_PHASE_END ||
        contact->phase == TACTUS_CONTACT_PHASE_CANCEL) {
        slot->active = 0;
    }
}

void tactus_core_submit_gesture(
    tactus *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    const tactus_gesture_event *gesture) {
    if (!core || !device || device->owner != core || !gesture) return;
    if (gesture->kind <= TACTUS_GESTURE_NONE ||
        gesture->kind > TACTUS_GESTURE_ROTATE ||
        gesture->phase < TACTUS_GESTURE_PHASE_BEGIN ||
        gesture->phase > TACTUS_GESTURE_PHASE_CANCEL) {
        return;
    }
    if (!core_accepting_input(core)) return;
    if (timestamp_ns == 0) timestamp_ns = tactus_now_ns();

    const tactus_event event = {
        .timestamp_ns = timestamp_ns,
        .type = TACTUS_EVENT_GESTURE,
        .flags = 0,
        .device_id = device->id,
        .value = (int32_t)gesture->kind,
        .frame = core_assign_frame(device, frame),
        .data.gesture = *gesture,
    };
    ring_emit(core, &event);
}

void tactus_core_submit_text(
    tactus *core,
    tactus_device_token *device,
    uint64_t timestamp_ns,
    uint32_t frame,
    uint32_t codepoint) {
    if (!core || !device || device->owner != core) return;
    if (codepoint == 0 || codepoint > 0x10FFFFu ||
        (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
        return;
    }
    if (!core_accepting_input(core)) return;
    if (timestamp_ns == 0) timestamp_ns = tactus_now_ns();

    const tactus_event event = {
        .timestamp_ns = timestamp_ns,
        .type = TACTUS_EVENT_TEXT,
        .flags = 0,
        .device_id = device->id,
        .frame = core_assign_frame(device, frame),
        .data.codepoint = codepoint,
    };
    ring_emit(core, &event);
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
        out->max_contacts = device->max_contacts;
        out->output_count = device->output_count;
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
        if (device->output_count > 0) {
            out->outputs = (tactus_output_info *)calloc(
                device->output_count, sizeof(*out->outputs));
            if (!out->outputs) goto snapshot_fail;
            for (uint32_t o = 0; o < device->output_count; ++o) {
                const tactus_reg_output *src = &device->outputs[o];
                tactus_output_info *dst =
                    (tactus_output_info *)&out->outputs[o];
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

static void core_free_output_command(struct tactus_output_command *cmd) {
    if (!cmd) return;
    free(cmd->data);
    free(cmd);
}

static void core_discard_output_commands(tactus *input) {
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

static void core_process_commands(tactus *input) {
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
        switch (cmd->kind) {
            case TACTUS_OUTPUT_COMMAND_SCALAR:
                if (input->ops->output_scalar) {
                    (void)input->ops->output_scalar(
                        input, cmd->device_id, cmd->output_id, cmd->value);
                }
                break;
            case TACTUS_OUTPUT_COMMAND_RUMBLE:
                if (input->ops->rumble) {
                    (void)input->ops->rumble(
                        input, cmd->device_id, cmd->low, cmd->high,
                        cmd->duration_ms);
                }
                break;
            case TACTUS_OUTPUT_COMMAND_REPORT:
                if (input->ops->output_report) {
                    (void)input->ops->output_report(
                        input, cmd->device_id, cmd->output_id,
                        cmd->data, cmd->data_size);
                }
                break;
            default:
                break;
        }
        core_free_output_command(cmd);
    }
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
    input->command_lock = calloc(1, sizeof(tactus_core_lock));
    if (!input->command_lock) {
        core_lock_destroy(input->device_lock);
        free(input->device_lock);
        core_deallocate(input);
        return NULL;
    }
    core_lock_init(input->command_lock);
    input->command_head = NULL;
    input->command_tail = NULL;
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
    if (input->command_lock) {
        core_discard_output_commands(input);
        core_lock_destroy(input->command_lock);
        free(input->command_lock);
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


const char *tactus_gamepad_button_label(
    tactus_control_role role, tactus_gamepad_layout layout) {
    switch (layout) {
        case TACTUS_GAMEPAD_LAYOUT_XBOX:
            switch (role) {
                case TACTUS_ROLE_GAMEPAD_SOUTH: return "A";
                case TACTUS_ROLE_GAMEPAD_EAST: return "B";
                case TACTUS_ROLE_GAMEPAD_WEST: return "X";
                case TACTUS_ROLE_GAMEPAD_NORTH: return "Y";
                case TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER: return "LB";
                case TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER: return "RB";
                case TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER: return "LT";
                case TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER: return "RT";
                case TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON: return "LS";
                case TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON: return "RS";
                case TACTUS_ROLE_GAMEPAD_START: return "Menu";
                case TACTUS_ROLE_GAMEPAD_SELECT: return "View";
                case TACTUS_ROLE_GAMEPAD_HOME: return "Xbox";
                default: break;
            }
            break;
        case TACTUS_GAMEPAD_LAYOUT_PLAYSTATION:
            switch (role) {
                case TACTUS_ROLE_GAMEPAD_SOUTH: return "Cross";
                case TACTUS_ROLE_GAMEPAD_EAST: return "Circle";
                case TACTUS_ROLE_GAMEPAD_WEST: return "Square";
                case TACTUS_ROLE_GAMEPAD_NORTH: return "Triangle";
                case TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER: return "L1";
                case TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER: return "R1";
                case TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER: return "L2";
                case TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER: return "R2";
                case TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON: return "L3";
                case TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON: return "R3";
                case TACTUS_ROLE_GAMEPAD_START: return "Options";
                case TACTUS_ROLE_GAMEPAD_SELECT: return "Create";
                case TACTUS_ROLE_GAMEPAD_HOME: return "PS";
                default: break;
            }
            break;
        case TACTUS_GAMEPAD_LAYOUT_NINTENDO:
            switch (role) {
                case TACTUS_ROLE_GAMEPAD_SOUTH: return "B";
                case TACTUS_ROLE_GAMEPAD_EAST: return "A";
                case TACTUS_ROLE_GAMEPAD_WEST: return "Y";
                case TACTUS_ROLE_GAMEPAD_NORTH: return "X";
                case TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER: return "L";
                case TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER: return "R";
                case TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER: return "ZL";
                case TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER: return "ZR";
                case TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON: return "L Stick";
                case TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON: return "R Stick";
                case TACTUS_ROLE_GAMEPAD_START: return "Plus";
                case TACTUS_ROLE_GAMEPAD_SELECT: return "Minus";
                case TACTUS_ROLE_GAMEPAD_HOME: return "Home";
                default: break;
            }
            break;
        case TACTUS_GAMEPAD_LAYOUT_GENERIC:
        default:
            switch (role) {
                case TACTUS_ROLE_GAMEPAD_SOUTH: return "South";
                case TACTUS_ROLE_GAMEPAD_EAST: return "East";
                case TACTUS_ROLE_GAMEPAD_WEST: return "West";
                case TACTUS_ROLE_GAMEPAD_NORTH: return "North";
                case TACTUS_ROLE_GAMEPAD_DPAD_UP: return "D-Pad Up";
                case TACTUS_ROLE_GAMEPAD_DPAD_DOWN: return "D-Pad Down";
                case TACTUS_ROLE_GAMEPAD_DPAD_LEFT: return "D-Pad Left";
                case TACTUS_ROLE_GAMEPAD_DPAD_RIGHT: return "D-Pad Right";
                case TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER: return "Left Bumper";
                case TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER: return "Right Bumper";
                case TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER: return "Left Trigger";
                case TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER: return "Right Trigger";
                case TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON: return "Left Stick";
                case TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON: return "Right Stick";
                case TACTUS_ROLE_GAMEPAD_START: return "Start";
                case TACTUS_ROLE_GAMEPAD_SELECT: return "Select";
                case TACTUS_ROLE_GAMEPAD_HOME: return "Home";
                default: return NULL;
            }
    }
    return NULL;
}

static tactus_device_token *core_find_device_locked(
    tactus *core, uint32_t device_id) {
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
    tactus *input, struct tactus_output_command *cmd) {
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

int tactus_set_output(
    tactus *input, uint32_t device_id, uint32_t output_id, int32_t value) {
    if (!input || !input->device_lock || !input->ops ||
        !input->ops->output_scalar) {
        return -1;
    }
    core_lock_acquire(input->device_lock);
    tactus_device_token *device = core_find_device_locked(input, device_id);
    tactus_reg_output *output = core_find_output_locked(device, output_id);
    if (!output || output->kind != TACTUS_OUTPUT_KIND_LED) {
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

int tactus_rumble(
    tactus *input, uint32_t device_id, int32_t low, int32_t high,
    uint32_t duration_ms) {
    if (!input || !input->device_lock || !input->ops || !input->ops->rumble) {
        return -1;
    }
    core_lock_acquire(input->device_lock);
    tactus_device_token *device = core_find_device_locked(input, device_id);
    core_lock_release(input->device_lock);
    if (!device) return -1;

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

int tactus_send_output_report(
    tactus *input, uint32_t device_id, uint32_t output_id,
    const void *data, size_t size) {
    if (!input || !input->device_lock || !input->ops ||
        !input->ops->output_report || !data || size == 0) {
        return -1;
    }
    core_lock_acquire(input->device_lock);
    tactus_device_token *device = core_find_device_locked(input, device_id);
    tactus_reg_output *output = core_find_output_locked(device, output_id);
    if (!output ||
        (output->kind != TACTUS_OUTPUT_KIND_FEATURE_REPORT &&
         output->kind != TACTUS_OUTPUT_KIND_OUTPUT_REPORT) ||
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
