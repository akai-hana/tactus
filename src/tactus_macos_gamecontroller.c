/* SPDX-License-Identifier: MPL-2.0 */
/* macOS GameController framework gamepad adapter. */
#include "tactus_macos_internal.h"

uint64_t macos_now_ns(const macos_state *st) {
    const uint64_t ticks = mach_absolute_time();
    if (!st || st->timebase_denom == 0 || st->timebase_numer == 0) return 0;
    uint64_t ns = 0;
    if (!tactus_timestamp_from_ticks(
            ticks, st->timebase_numer, st->timebase_denom, &ns)) {
        return 0;
    }
    return ns;
}

void *macos_objc_id(void *obj, const char *name) {
    if (!obj || !name) return NULL;
    SEL sel = sel_registerName(name);
    return ((void *(*)(void *, SEL))objc_msgSend)(obj, sel);
}

void *macos_objc_id_ulong(void *obj, const char *name, unsigned long arg) {
    if (!obj || !name) return NULL;
    SEL sel = sel_registerName(name);
    return ((void *(*)(void *, SEL, unsigned long))objc_msgSend)(obj, sel, arg);
}

unsigned long macos_objc_ulong(void *obj, const char *name) {
    if (!obj || !name) return 0;
    SEL sel = sel_registerName(name);
    return ((unsigned long (*)(void *, SEL))objc_msgSend)(obj, sel);
}

float macos_objc_float(void *obj, const char *name) {
    if (!obj || !name) return 0.0f;
    SEL sel = sel_registerName(name);
    return ((float (*)(void *, SEL))objc_msgSend)(obj, sel);
}

int macos_objc_bool(void *obj, const char *name) {
    if (!obj || !name) return 0;
    SEL sel = sel_registerName(name);
    return ((BOOL (*)(void *, SEL))objc_msgSend)(obj, sel) != 0;
}

void *macos_objc_retain(void *obj) {
    if (!obj) return NULL;
    return ((void *(*)(void *, SEL))objc_msgSend)(
        obj, sel_registerName("retain"));
}

void macos_objc_release(void *obj) {
    if (!obj) return;
    ((void (*)(void *, SEL))objc_msgSend)(
        obj, sel_registerName("release"));
}

int macos_gc_button_pressed(void *gamepad, int index) {
    static const struct {
        const char *selector;
        const char *dpad_direction;
    } buttons[15] = {
        { "buttonA", NULL },
        { "buttonB", NULL },
        { "buttonX", NULL },
        { "buttonY", NULL },
        { "up", "dpad" },
        { "down", "dpad" },
        { "left", "dpad" },
        { "right", "dpad" },
        { "leftShoulder", NULL },
        { "rightShoulder", NULL },
        { "buttonMenu", NULL },
        { "buttonOptions", NULL },
        { "buttonHome", NULL },
        { "leftThumbstickButton", NULL },
        { "rightThumbstickButton", NULL },
    };
    if (index < 0 || index >= 15) return 0;
    void *target = gamepad;
    if (buttons[index].dpad_direction) {
        target = macos_objc_id(gamepad, buttons[index].dpad_direction);
    }
    void *button = macos_objc_id(target, buttons[index].selector);
    return button ? macos_objc_bool(button, "pressed") : 0;
}

float macos_gc_axis_value(void *gamepad, int index) {
    switch (index) {
        case 0:
        case 1: {
            void *stick = macos_objc_id(gamepad, "leftThumbstick");
            return macos_objc_float(
                macos_objc_id(stick, index == 0 ? "xAxis" : "yAxis"),
                "value");
        }
        case 2:
        case 3: {
            void *stick = macos_objc_id(gamepad, "rightThumbstick");
            return macos_objc_float(
                macos_objc_id(stick, index == 2 ? "xAxis" : "yAxis"),
                "value");
        }
        case 4:
            return macos_objc_float(
                macos_objc_id(gamepad, "leftTrigger"), "value");
        case 5:
            return macos_objc_float(
                macos_objc_id(gamepad, "rightTrigger"), "value");
        default:
            return 0.0f;
    }
}

static const tactus_gamepad_button_spec macos_gc_buttons[15] = {
    { 1u << 0, TACT_ROLE_GAMEPAD_SOUTH, NULL },
    { 1u << 1, TACT_ROLE_GAMEPAD_EAST, NULL },
    { 1u << 2, TACT_ROLE_GAMEPAD_WEST, NULL },
    { 1u << 3, TACT_ROLE_GAMEPAD_NORTH, NULL },
    { 1u << 4, TACT_ROLE_GAMEPAD_DPAD_UP, NULL },
    { 1u << 5, TACT_ROLE_GAMEPAD_DPAD_DOWN, NULL },
    { 1u << 6, TACT_ROLE_GAMEPAD_DPAD_LEFT, NULL },
    { 1u << 7, TACT_ROLE_GAMEPAD_DPAD_RIGHT, NULL },
    { 1u << 8, TACT_ROLE_GAMEPAD_LEFT_SHOULDER, NULL },
    { 1u << 9, TACT_ROLE_GAMEPAD_RIGHT_SHOULDER, NULL },
    { 1u << 10, TACT_ROLE_GAMEPAD_START, NULL },
    { 1u << 11, TACT_ROLE_GAMEPAD_SELECT, NULL },
    { 1u << 12, TACT_ROLE_GAMEPAD_HOME, NULL },
    { 1u << 13, TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON, NULL },
    { 1u << 14, TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON, NULL },
};

static const tactus_gamepad_axis_spec macos_gc_axes[6] = {
    { TACT_ROLE_GAMEPAD_LEFT_STICK_X, NULL,
      -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_LEFT_STICK_Y, NULL,
      -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_RIGHT_STICK_X, NULL,
      -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_RIGHT_STICK_Y, NULL,
      -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_LEFT_TRIGGER, NULL, 0, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_RIGHT_TRIGGER, NULL, 0, TACT_AXIS_FULL_SCALE },
};

static const tactus_gamepad_layout macos_gc_layout = {
    .native_type = MACOS_NATIVE_GAMECONTROLLER,
    .vendor_id = 0,
    .device_name = "GameController Gamepad",
    .button_name = "GameController Button",
    .axis_name = "GameController Axis",
    .buttons = macos_gc_buttons,
    .button_count = 15,
    .axes = macos_gc_axes,
    .axis_count = 6,
    .button_usage_page = 0,
    .axis_usage_page = 0,
    .axis_usage_base = 0,
    .sequential_button_codes = 1,
    .sequential_axis_codes = 1,
    .rumble_max = 0,
};

int macos_gc_register(
    macos_state *st, macos_gc_device *dev, void *controller) {
    memset(dev, 0, sizeof(*dev));
    if (tactus_gamepad_register_layout(
            st->host, &macos_gc_layout, &dev->token,
            dev->button_ids, dev->axis_ids) != 0) {
        dev->token = NULL;
        return -1;
    }
    dev->controller = macos_objc_retain(controller);
    return 0;
}

void macos_gc_sync(macos_state *st) {
    if (!st || !st->host || !st->gc_available) return;
    void *pool_class = objc_getClass("NSAutoreleasePool");
    void *pool = pool_class
        ? macos_objc_id(macos_objc_id(pool_class, "alloc"), "init") : NULL;
    Class controller_class = objc_getClass("GCController");
    void *controllers = controller_class
        ? macos_objc_id((void *)controller_class, "controllers") : NULL;
    if (controllers) controllers = macos_objc_retain(controllers);
    unsigned long count = controllers
        ? macos_objc_ulong(controllers, "count") : 0;
    if (count > 16) count = 16;
    void *current[16];
    for (unsigned long i = 0; i < count; ++i) {
        current[i] = macos_objc_id_ulong(controllers, "objectAtIndex:", i);
    }

    for (size_t i = 0; i < st->gc_device_count;) {
        macos_gc_device *dev = &st->gc_devices[i];
        int present = 0;
        for (unsigned long j = 0; j < count; ++j) {
            if (current[j] == dev->controller) {
                present = 1;
                break;
            }
        }
        if (present) {
            ++i;
            continue;
        }
        if (dev->token) {
            tactus_backend_unregister_device(st->host, dev->token);
            dev->token = NULL;
        }
        macos_objc_release(dev->controller);
        if (i + 1 < st->gc_device_count) {
            memmove(
                &st->gc_devices[i], &st->gc_devices[i + 1],
                (st->gc_device_count - i - 1) * sizeof(st->gc_devices[0]));
        }
        --st->gc_device_count;
        memset(&st->gc_devices[st->gc_device_count], 0,
               sizeof(st->gc_devices[0]));
    }

    for (unsigned long j = 0; j < count; ++j) {
        if (!current[j]) continue;
        if (!macos_objc_id(current[j], "extendedGamepad")) continue;
        int known = 0;
        for (size_t i = 0; i < st->gc_device_count; ++i) {
            if (st->gc_devices[i].controller == current[j]) {
                known = 1;
                break;
            }
        }
        if (known || st->gc_device_count >= 8) continue;
        macos_gc_device *dev = &st->gc_devices[st->gc_device_count];
        if (macos_gc_register(st, dev, current[j]) == 0) {
            ++st->gc_device_count;
        }
    }

    const uint64_t timestamp = macos_now_ns(st);
    for (size_t i = 0; i < st->gc_device_count; ++i) {
        macos_gc_device *dev = &st->gc_devices[i];
        if (!dev->token) continue;
        void *gamepad = macos_objc_id(dev->controller, "extendedGamepad");
        if (!gamepad) continue;
        uint32_t buttons = 0;
        uint32_t button_masks[15];
        for (int b = 0; b < 15; ++b) {
            button_masks[b] = macos_gc_buttons[b].mask;
            if (macos_gc_button_pressed(gamepad, b)) {
                buttons |= button_masks[b];
            }
        }
        int32_t axes[6];
        for (int a = 0; a < 6; ++a) {
            const float raw = macos_gc_axis_value(gamepad, a);
            int32_t value = 0;
            if (a < 4) {
                const float scaled = raw * (float)TACT_AXIS_FULL_SCALE;
                if (scaled >= (float)TACT_AXIS_FULL_SCALE) {
                    value = TACT_AXIS_FULL_SCALE;
                } else if (scaled <= -(float)TACT_AXIS_FULL_SCALE) {
                    value = -TACT_AXIS_FULL_SCALE;
                } else {
                    value = (int32_t)(scaled >= 0.0f
                        ? scaled + 0.5f : scaled - 0.5f);
                }
            } else {
                const float scaled = raw * (float)TACT_AXIS_FULL_SCALE;
                if (scaled <= 0.0f) value = 0;
                else if (scaled >= (float)TACT_AXIS_FULL_SCALE) {
                    value = TACT_AXIS_FULL_SCALE;
                } else {
                    value = (int32_t)(scaled + 0.5f);
                }
            }
            axes[a] = value;
        }
        tactus_frame_entry entries[21];
        const size_t entry_count = tactus_gamepad_diff_state(
            entries, 21, button_masks, dev->button_ids, 15,
            buttons, &dev->last_buttons,
            axes, dev->axis_ids, 6, dev->last_axes, dev->has_state);
        dev->has_state = 1;
        if (entry_count > 0) {
            (void)tactus_backend_submit_frame(
                st->host, dev->token, timestamp, 0, entries, entry_count);
        }
    }
    if (controllers) macos_objc_release(controllers);
    if (pool) {
        ((void (*)(void *, SEL))objc_msgSend)(
            pool, sel_registerName("drain"));
    }
}

void macos_gc_init(macos_state *st) {
    if (!st) return;
    st->gc_available = objc_getClass("GCController") != NULL;
    st->gc_device_count = 0;
    memset(st->gc_devices, 0, sizeof(st->gc_devices));
}

void macos_gc_shutdown(macos_state *st) {
    if (!st) return;
    for (size_t i = 0; i < st->gc_device_count; ++i) {
        if (st->gc_devices[i].token && st->host) {
            tactus_backend_unregister_device(st->host, st->gc_devices[i].token);
            st->gc_devices[i].token = NULL;
        }
        macos_objc_release(st->gc_devices[i].controller);
        st->gc_devices[i].controller = NULL;
    }
    st->gc_device_count = 0;
}
