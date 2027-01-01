/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Backend descriptor registry. Built-in entries are compile-guarded and
 * statically initialized; out-of-tree backends append heap-stable entries at
 * runtime and remain valid for the process lifetime so active handles survive.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "tactus_internal.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sched.h>
#endif

static int probe_always(void) { return 1; }

#if !defined(TACTUS_HAS_MACOS) && !defined(TACTUS_HAS_WIN32)
#if defined(TACTUS_HAS_WAYLAND)
static int probe_wayland(void) {
    const char *display = getenv("WAYLAND_DISPLAY");
    if (display && display[0]) return 1;
    const char *session = getenv("XDG_SESSION_TYPE");
    if (session && strcmp(session, "wayland") == 0) return 1;
    return 0;
}
#endif

#if defined(TACTUS_HAS_X11)
static int probe_x11(void) {
    const char *display = getenv("DISPLAY");
    return display && display[0] ? 1 : 0;
}
#endif
#endif

typedef struct tactus_builtin_desc {
    tactus_registry_entry entry;
    int (*probe)(void);
} tactus_builtin_desc;

#define TACTUS_BUILTIN(name_, selector_, priority_, ops_, probe_) \
    { .entry = { .name = name_, .selector = selector_, \
                 .auto_priority = priority_, .ops = ops_, \
                 .builtin = 1, .active = 1 }, \
      .probe = probe_ }

static tactus_builtin_desc builtins[] = {
#if defined(TACTUS_HAS_MACOS)
    TACTUS_BUILTIN("macos_hid", TACT_BACKEND_MACOS_HID, 1000,
                   &tactus_macos_ops, probe_always),
#elif defined(TACTUS_HAS_WIN32)
    TACTUS_BUILTIN("win32", TACT_BACKEND_WIN32, 1000,
                   &tactus_win32_ops, probe_always),
#else
#if defined(TACTUS_HAS_WAYLAND)
    TACTUS_BUILTIN("wayland", TACT_BACKEND_WAYLAND, 300,
                   &tactus_wayland_ops, probe_wayland),
#endif
#if defined(TACTUS_HAS_X11)
    TACTUS_BUILTIN("x11_xi2", TACT_BACKEND_X11_XI2, 200,
                   &tactus_x11_ops, probe_x11),
#endif
#if defined(TACTUS_HAS_EVDEV)
    TACTUS_BUILTIN("evdev", TACT_BACKEND_EVDEV, 100,
                   &tactus_evdev_ops, probe_always),
#endif
#endif
#ifdef TACTUS_ENABLE_TEST_BACKEND
    TACTUS_BUILTIN("test", TACT_BACKEND_TEST, 0, &tactus_test_ops, probe_always),
#endif
};

enum { BUILTIN_COUNT = sizeof(builtins) / sizeof(builtins[0]) };
enum { CUSTOM_CAPACITY = 64 };

static _Atomic int custom_lock;
static tactus_registry_entry *custom_entries[CUSTOM_CAPACITY];

static void custom_lock_acquire(void) {
    unsigned spins = 0;
    while (atomic_exchange_explicit(&custom_lock, 1, memory_order_acquire)) {
#ifdef _WIN32
        SwitchToThread();
#else
        if ((++spins & 15u) == 0) sched_yield();
#endif
    }
}

static void custom_lock_release(void) {
    atomic_store_explicit(&custom_lock, 0, memory_order_release);
}

#ifdef TACTUS_ENABLE_CUSTOM_BACKEND
static char *registry_dup(const char *text) {
    if (!text) return NULL;
    const size_t length = strlen(text) + 1;
    char *copy = (char *)malloc(length);
    if (copy) memcpy(copy, text, length);
    return copy;
}
#endif

static void registry_set_error(char *error, size_t error_cap, const char *text) {
    if (!error || error_cap == 0) return;
    if (!text) text = "";
    snprintf(error, error_cap, "%s", text);
}

static uint32_t entry_flags(const tactus_registry_entry *entry) {
    return entry && entry->ops ? entry->ops->flags : 0;
}

static int entry_active(const tactus_registry_entry *entry) {
    return entry && atomic_load_explicit(
        &entry->active, memory_order_acquire);
}

static const tactus_registry_entry *builtin_entry(size_t index) {
    return &builtins[index].entry;
}

static const tactus_registry_entry *find_active_custom_locked(const char *name) {
    if (!name) return NULL;
    for (size_t i = 0; i < CUSTOM_CAPACITY; ++i) {
        tactus_registry_entry *entry = custom_entries[i];
        if (entry && entry_active(entry) && strcmp(entry->name, name) == 0) {
            return entry;
        }
    }
    return NULL;
}

const tactus_registry_entry *tactus_registry_find_selector(tact_backend selector) {
    for (size_t i = 0; i < BUILTIN_COUNT; ++i) {
        const tactus_registry_entry *entry = builtin_entry(i);
        if (entry->selector == selector) return entry;
    }
    return NULL;
}

const tactus_registry_entry *tactus_registry_find_name(const char *name) {
    if (!name || !name[0]) return NULL;
    for (size_t i = 0; i < BUILTIN_COUNT; ++i) {
        const tactus_registry_entry *entry = builtin_entry(i);
        if (strcmp(entry->name, name) == 0) return entry;
    }
    custom_lock_acquire();
    const tactus_registry_entry *entry = find_active_custom_locked(name);
    custom_lock_release();
    return entry;
}

static const struct {
    tact_backend selector;
    const char *name;
} selector_names[] = {
    {TACT_BACKEND_NONE, "none"},
    {TACT_BACKEND_AUTO, "auto"},
    {TACT_BACKEND_X11_XI2, "x11_xi2"},
    {TACT_BACKEND_EVDEV, "evdev"},
    {TACT_BACKEND_WIN32, "win32"},
    {TACT_BACKEND_MACOS_HID, "macos_hid"},
    {TACT_BACKEND_TEST, "test"},
    {TACT_BACKEND_WAYLAND, "wayland"},
    {TACT_BACKEND_CUSTOM, "custom"},
};

int tactus_registry_selector_known(tact_backend selector) {
    for (size_t i = 0; i < sizeof(selector_names) / sizeof(selector_names[0]); ++i) {
        if (selector_names[i].selector == selector) return 1;
    }
    return 0;
}

const char *tactus_registry_selector_name(tact_backend selector) {
    for (size_t i = 0; i < sizeof(selector_names) / sizeof(selector_names[0]); ++i) {
        if (selector_names[i].selector == selector) return selector_names[i].name;
    }
    return "unknown";
}

typedef struct auto_candidate {
    const tactus_registry_entry *entry;
    int priority;
} auto_candidate;

size_t tactus_registry_collect_auto(
    const tactus_registry_entry **out, size_t capacity) {
    if (!out || capacity == 0) return 0;
    auto_candidate found[BUILTIN_COUNT + CUSTOM_CAPACITY];
    size_t count = 0;

    for (size_t i = 0; i < BUILTIN_COUNT; ++i) {
        const tactus_registry_entry *entry = builtin_entry(i);
        if (entry->auto_priority <= 0 || !builtins[i].probe()) continue;
        found[count].entry = entry;
        found[count].priority = entry->auto_priority;
        ++count;
    }

    custom_lock_acquire();
    for (size_t i = 0; i < CUSTOM_CAPACITY; ++i) {
        tactus_registry_entry *entry = custom_entries[i];
        if (!entry_active(entry) || entry->auto_priority <= 0) continue;
        if (count < BUILTIN_COUNT + CUSTOM_CAPACITY) {
            found[count].entry = entry;
            found[count].priority = entry->auto_priority;
            ++count;
        }
    }
    custom_lock_release();

    for (size_t i = 1; i < count; ++i) {
        auto_candidate key = found[i];
        size_t j = i;
        while (j > 0 && found[j - 1].priority < key.priority) {
            found[j] = found[j - 1];
            --j;
        }
        found[j] = key;
    }

    const size_t n = count < capacity ? count : capacity;
    for (size_t i = 0; i < n; ++i) out[i] = found[i].entry;
    return n;
}

uint32_t tactus_registry_compiled_features(void) {
    uint32_t mask = 0;
    for (size_t i = 0; i < BUILTIN_COUNT; ++i) {
        const tactus_registry_entry *entry = builtin_entry(i);
        mask |= entry_flags(entry);
    }
    custom_lock_acquire();
    for (size_t i = 0; i < CUSTOM_CAPACITY; ++i) {
        tactus_registry_entry *entry = custom_entries[i];
        if (entry_active(entry)) mask |= entry_flags(entry);
    }
    custom_lock_release();
    return mask;
}

int tactus_registry_register(
    const tact_backend_desc *desc, char *error, size_t error_cap) {
#ifdef TACTUS_ENABLE_CUSTOM_BACKEND
    if (!desc || !desc->name || !desc->name[0] || !desc->ops) {
        registry_set_error(error, error_cap, "invalid backend descriptor");
        return -1;
    }
    if (desc->ops->abi_version != TACT_BACKEND_ABI_VERSION) {
        registry_set_error(error, error_cap, "unsupported backend ABI version");
        return -1;
    }
    if (!desc->ops->start || !desc->ops->stop ||
        !desc->ops->wake || !desc->ops->wait) {
        registry_set_error(
            error, error_cap,
            "backend must implement start, stop, wake, and wait");
        return -1;
    }
    if (desc->auto_priority < 0) {
        registry_set_error(error, error_cap, "negative auto_priority");
        return -1;
    }

    custom_lock_acquire();
    if (find_active_custom_locked(desc->name)) {
        custom_lock_release();
        registry_set_error(error, error_cap, "backend name already registered");
        return -1;
    }
    for (size_t i = 0; i < BUILTIN_COUNT; ++i) {
        const tactus_registry_entry *builtin = builtin_entry(i);
        if (strcmp(builtin->name, desc->name) == 0) {
            custom_lock_release();
            registry_set_error(error, error_cap, "backend name is reserved");
            return -1;
        }
    }
    size_t slot = CUSTOM_CAPACITY;
    for (size_t i = 0; i < CUSTOM_CAPACITY; ++i) {
        if (!custom_entries[i]) {
            slot = i;
            break;
        }
    }
    if (slot == CUSTOM_CAPACITY) {
        custom_lock_release();
        registry_set_error(error, error_cap, "backend registry is full");
        return -1;
    }
    tactus_registry_entry *entry =
        (tactus_registry_entry *)calloc(1, sizeof(*entry));
    char *name = registry_dup(desc->name);
    if (!entry || !name) {
        free(entry);
        free(name);
        custom_lock_release();
        registry_set_error(error, error_cap, "backend registration allocation failed");
        return -1;
    }
    entry->name = name;
    entry->selector = TACT_BACKEND_CUSTOM;
    entry->auto_priority = desc->auto_priority;
    entry->ops = desc->ops;
    entry->builtin = 0;
    atomic_store_explicit(&entry->active, 1, memory_order_release);
    custom_entries[slot] = entry;
    custom_lock_release();
    return 0;
#else
    (void)desc;
    registry_set_error(error, error_cap, "custom backend support is disabled");
    return -1;
#endif
}

int tactus_registry_unregister(const char *name) {
#ifdef TACTUS_ENABLE_CUSTOM_BACKEND
    if (!name || !name[0]) return -1;
    custom_lock_acquire();
    for (size_t i = 0; i < CUSTOM_CAPACITY; ++i) {
        tactus_registry_entry *entry = custom_entries[i];
        if (entry && entry_active(entry) && strcmp(entry->name, name) == 0) {
            atomic_store_explicit(
                &entry->active, 0, memory_order_release);
            custom_lock_release();
            return 0;
        }
    }
    custom_lock_release();
    return -1;
#else
    (void)name;
    return -1;
#endif
}

int tact_register_backend(const tact_backend_desc *desc) {
    return tactus_registry_register(desc, NULL, 0);
}

int tact_unregister_backend(const char *name) {
    return tactus_registry_unregister(name);
}
