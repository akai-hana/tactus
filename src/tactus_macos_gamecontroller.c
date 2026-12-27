/* SPDX-License-Identifier: MPL-2.0 */
/* tactus_macos.c split: gamecontroller concern. */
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
    void *button = NULL;
    switch (index) {
        case 0: button = macos_objc_id(gamepad, "buttonA"); break;
        case 1: button = macos_objc_id(gamepad, "buttonB"); break;
        case 2: button = macos_objc_id(gamepad, "buttonX"); break;
        case 3: button = macos_objc_id(gamepad, "buttonY"); break;
        case 4: {
            void *dpad = macos_objc_id(gamepad, "dpad");
            button = macos_objc_id(dpad, "up");
            break;
        }
        case 5: {
            void *dpad = macos_objc_id(gamepad, "dpad");
            button = macos_objc_id(dpad, "down");
            break;
        }
        case 6: {
            void *dpad = macos_objc_id(gamepad, "dpad");
            button = macos_objc_id(dpad, "left");
            break;
        }
        case 7: {
            void *dpad = macos_objc_id(gamepad, "dpad");
            button = macos_objc_id(dpad, "right");
            break;
        }
        case 8: button = macos_objc_id(gamepad, "leftShoulder"); break;
        case 9: button = macos_objc_id(gamepad, "rightShoulder"); break;
        case 10: button = macos_objc_id(gamepad, "buttonMenu"); break;
        case 11: button = macos_objc_id(gamepad, "buttonOptions"); break;
        case 12: button = macos_objc_id(gamepad, "buttonHome"); break;
        case 13: button = macos_objc_id(gamepad, "leftThumbstickButton"); break;
        case 14: button = macos_objc_id(gamepad, "rightThumbstickButton"); break;
        default: break;
    }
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

int macos_gc_register(
    macos_state *st, macos_gc_device *dev, void *controller) {
    tactus_control_desc controls[21];
    memset(controls, 0, sizeof(controls));
    static const tact_control_role button_roles[15] = {
        TACT_ROLE_GAMEPAD_SOUTH,
        TACT_ROLE_GAMEPAD_EAST,
        TACT_ROLE_GAMEPAD_WEST,
        TACT_ROLE_GAMEPAD_NORTH,
        TACT_ROLE_GAMEPAD_DPAD_UP,
        TACT_ROLE_GAMEPAD_DPAD_DOWN,
        TACT_ROLE_GAMEPAD_DPAD_LEFT,
        TACT_ROLE_GAMEPAD_DPAD_RIGHT,
        TACT_ROLE_GAMEPAD_LEFT_SHOULDER,
        TACT_ROLE_GAMEPAD_RIGHT_SHOULDER,
        TACT_ROLE_GAMEPAD_START,
        TACT_ROLE_GAMEPAD_SELECT,
        TACT_ROLE_GAMEPAD_HOME,
        TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON,
        TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON,
    };
    static const tact_control_role axis_roles[6] = {
        TACT_ROLE_GAMEPAD_LEFT_STICK_X,
        TACT_ROLE_GAMEPAD_LEFT_STICK_Y,
        TACT_ROLE_GAMEPAD_RIGHT_STICK_X,
        TACT_ROLE_GAMEPAD_RIGHT_STICK_Y,
        TACT_ROLE_GAMEPAD_LEFT_TRIGGER,
        TACT_ROLE_GAMEPAD_RIGHT_TRIGGER,
    };
    for (int i = 0; i < 15; ++i) {
        tactus_control_desc *desc = &controls[i];
        desc->kind = TACT_CONTROL_KIND_BUTTON;
        desc->role = button_roles[i];
        desc->native_type = MACOS_NATIVE_GAMECONTROLLER;
        desc->native_code = (uint32_t)i + 1u;
        desc->min_value = 0;
        desc->max_value = 1;
        desc->neutral_value = 0;
        desc->initial_value = 0;
        desc->name = "GameController Button";
    }
    for (int i = 0; i < 6; ++i) {
        tactus_control_desc *desc = &controls[15 + i];
        desc->kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS;
        desc->role = axis_roles[i];
        desc->flags = i < 4 ? TACT_CONTROL_FLAG_BIPOLAR : 0;
        desc->native_type = MACOS_NATIVE_GAMECONTROLLER;
        desc->native_code = (uint32_t)(15 + i) + 1u;
        desc->min_value = i < 4 ? -TACT_AXIS_FULL_SCALE : 0;
        desc->max_value = TACT_AXIS_FULL_SCALE;
        desc->neutral_value = 0;
        desc->initial_value = 0;
        desc->name = "GameController Axis";
    }
    const tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 0,
        .product_id = 0,
        .bus = 0,
        .name = "GameController Gamepad",
        .controls = controls,
        .control_count = 21,
        .max_contacts = 0,
        .outputs = NULL,
        .output_count = 0,
    };
    tactus_device_token *token =
        tactus_backend_register_device(st->host, &desc);
    if (!token) return -1;
    memset(dev, 0, sizeof(*dev));
    dev->controller = macos_objc_retain(controller);
    dev->token = token;
    for (int i = 0; i < 15; ++i) dev->button_ids[i] = (uint32_t)i + 1u;
    for (int i = 0; i < 6; ++i) dev->axis_ids[i] = (uint32_t)(15 + i) + 1u;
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
        tactus_frame_entry entries[21];
        size_t entry_count = 0;
        const int initial = !dev->has_state;
        for (int b = 0; b < 15; ++b) {
            const int pressed = macos_gc_button_pressed(gamepad, b) ? 1 : 0;
            const float last = dev->last_buttons[b];
            if (initial ? pressed != 0 : (float)pressed != last) {
                entries[entry_count].control_id = dev->button_ids[b];
                entries[entry_count].value = pressed;
                entries[entry_count].flags = 0;
                ++entry_count;
            }
            dev->last_buttons[b] = (float)pressed;
        }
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
            if (initial ? value != 0 : (float)value != dev->last_axes[a]) {
                entries[entry_count].control_id = dev->axis_ids[a];
                entries[entry_count].value = value;
                entries[entry_count].flags = 0;
                ++entry_count;
            }
            dev->last_axes[a] = (float)value;
        }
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
