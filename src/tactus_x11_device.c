/* SPDX-License-Identifier: MPL-2.0 */
/* X11 device discovery, registration, and state mapping. */
#include "tactus_x11_internal.h"

int32_t round_to_i32(double value) {
    if (value >= 2147483647.0) return 2147483647;
    if (value <= -2147483648.0) return -2147483648;
    return (int32_t)(value >= 0.0 ? value + 0.5 : value - 0.5);
}

tact_control_role tactus_x11_button_to_role(unsigned button) {
    switch (button) {
        case 1: return TACT_ROLE_POINTER_BUTTON_LEFT;
        case 2: return TACT_ROLE_POINTER_BUTTON_MIDDLE;
        case 3: return TACT_ROLE_POINTER_BUTTON_RIGHT;
        case 8: return TACT_ROLE_POINTER_BUTTON_BACK;
        case 9: return TACT_ROLE_POINTER_BUTTON_FORWARD;
        default: return TACT_ROLE_NONE;
    }
}

tact_control_role tactus_x11_keycode_to_role(unsigned keycode) {
    if (keycode < 8u) return TACT_ROLE_NONE;
    return tactus_linux_keycode_to_role(keycode - 8u);
}

int tactus_x11_button_to_wheel(
    unsigned button, int32_t *vertical, int32_t *horizontal) {
    int32_t v = 0;
    int32_t h = 0;
    switch (button) {
        case 4: v = 120; break;
        case 5: v = -120; break;
        case 6: h = -120; break; /* X11 button 6 scrolls left. */
        case 7: h = 120; break;  /* X11 button 7 scrolls right. */
        default: return 0;
    }
    if (vertical) *vertical = v;
    if (horizontal) *horizontal = h;
    return 1;
}

x11_device *x11_find_device(x11_state *st, int deviceid) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i].deviceid == deviceid) return &st->devices[i];
    }
    return NULL;
}

/* Touch/raw events may identify a master device (deviceid) and its slave
 * source (sourceid). Registered slave devices record their attachment so a
 * master id can be resolved back to a slave token when needed. */
x11_device *x11_find_attached_device(x11_state *st, int masterid) {
    x11_device *fallback = NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        x11_device *dev = &st->devices[i];
        if (dev->attachment != masterid) continue;
        if (dev->has_touch) return dev;
        if (!fallback) fallback = dev;
    }
    return fallback;
}

x11_device *x11_resolve_device(
    x11_state *st, int sourceid, int deviceid) {
    x11_device *dev = NULL;
    if (sourceid > 0) {
        dev = x11_find_device(st, sourceid);
        if (!dev) dev = x11_find_attached_device(st, sourceid);
    }
    if (!dev && deviceid > 0) {
        dev = x11_find_device(st, deviceid);
        if (!dev) dev = x11_find_attached_device(st, deviceid);
    }
    return dev;
}

x11_control_map *x11_find_control(
    x11_device *dev, uint32_t native_type, uint32_t native_code) {
    if (!dev) return NULL;
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].native_type == native_type &&
            dev->controls[i].native_code == native_code) {
            return &dev->controls[i];
        }
    }
    return NULL;
}

x11_control_map *x11_find_control_role(
    x11_device *dev, tact_control_role role) {
    if (!dev || role == TACT_ROLE_NONE) return NULL;
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].role == role) return &dev->controls[i];
    }
    return NULL;
}

int x11_add_control(
    tactus_control_desc **descs,
    x11_control_map **maps,
    size_t *count,
    size_t *capacity,
    const tactus_control_desc *src,
    const x11_control_map *map_src) {
    if (*count == *capacity) {
        const size_t next = *capacity ? *capacity * 2 : 32;
        tactus_control_desc *new_descs =
            (tactus_control_desc *)malloc(next * sizeof(*new_descs));
        x11_control_map *new_maps =
            (x11_control_map *)malloc(next * sizeof(*new_maps));
        if (!new_descs || !new_maps) {
            free(new_descs);
            free(new_maps);
            return -1;
        }
        if (*count > 0) {
            memcpy(new_descs, *descs, *count * sizeof(*new_descs));
            memcpy(new_maps, *maps, *count * sizeof(*new_maps));
        }
        free(*descs);
        free(*maps);
        *descs = new_descs;
        *maps = new_maps;
        *capacity = next;
    }
    x11_control_map map = *map_src;
    map.id = (uint32_t)(*count) + 1;
    tactus_control_desc desc = *src;
    desc.flags &= ~(uint32_t)TACT_CONTROL_FLAG_VALUE_VALID;
    (*descs)[*count] = desc;
    (*maps)[*count] = map;
    ++*count;
    return 0;
}

int x11_find_scroll_class(
    const XIDeviceInfo *info, int number, const XIScrollClassInfo **out) {
    for (int i = 0; i < info->num_classes; ++i) {
        const XIAnyClassInfo *any = info->classes[i];
        if (!any || any->type != XIScrollClass) continue;
        const XIScrollClassInfo *scroll = (const XIScrollClassInfo *)any;
        if (scroll->number != number) continue;
        if (out) *out = scroll;
        return 1;
    }
    return 0;
}

int x11_register_info(
    const tact_host *host, x11_state *st, const XIDeviceInfo *info, int deferred) {
    if (!info || !info->enabled) return 0;
    if (info->use != XISlavePointer && info->use != XISlaveKeyboard &&
        info->use != XIFloatingSlave) {
        return 0;
    }

    tactus_control_desc *descs = NULL;
    x11_control_map *maps = NULL;
    size_t count = 0;
    size_t capacity = 0;
    int button_count = 0;
    int has_scroll_v = 0;
    int has_scroll_h = 0;
    int has_key_class = 0;
    int has_abs = 0;
    int has_touch = 0;
    int touch_count = 0;
    int has_pointer_controls = 0;

    for (int i = 0; i < info->num_classes; ++i) {
        const XIAnyClassInfo *any = info->classes[i];
        if (!any) continue;
        if (any->type == XIButtonClass) {
            const XIButtonClassInfo *buttons =
                (const XIButtonClassInfo *)any;
            if (buttons->num_buttons > button_count) {
                button_count = buttons->num_buttons;
            }
        } else if (any->type == XIKeyClass) {
            has_key_class = 1;
        } else if (any->type == XITouchClass) {
            const XITouchClassInfo *touch =
                (const XITouchClassInfo *)any;
            has_touch = 1;
            if (touch->num_touches > touch_count) {
                touch_count = touch->num_touches;
            }
        } else if (any->type == XIScrollClass) {
            const XIScrollClassInfo *scroll =
                (const XIScrollClassInfo *)any;
            if (scroll->scroll_type == XIScrollTypeVertical) {
                has_scroll_v = 1;
            } else if (scroll->scroll_type == XIScrollTypeHorizontal) {
                has_scroll_h = 1;
            }
        }
    }

    if (has_key_class) {
        unsigned char keycodes[X11_KEYCODE_MAX];
        memset(keycodes, 0, sizeof(keycodes));
        for (int c = 0; c < info->num_classes; ++c) {
            const XIAnyClassInfo *any = info->classes[c];
            if (!any || any->type != XIKeyClass) continue;
            const XIKeyClassInfo *keys = (const XIKeyClassInfo *)any;
            for (int k = 0; k < keys->num_keycodes; ++k) {
                const int code = keys->keycodes[k];
                if (code >= 8 && code < (int)X11_KEYCODE_MAX) {
                    keycodes[code] = 1;
                }
            }
        }
        for (unsigned keycode = 8; keycode < X11_KEYCODE_MAX; ++keycode) {
            if (!keycodes[keycode]) continue;
            const tact_control_role role =
                tactus_x11_keycode_to_role(keycode);
            if (role == TACT_ROLE_NONE) continue;
            const tactus_control_desc desc = {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .role = role,
                .usage_page = 0x07,
                .native_type = X11_NATIVE_KEYCODE,
                .native_code = keycode,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "X11 Keyboard Key",
            };
            const x11_control_map map = {
                .native_type = X11_NATIVE_KEYCODE,
                .native_code = keycode,
                .kind = TACT_CONTROL_KIND_BUTTON,
                .role = role,
            };
            if (x11_add_control(
                    &descs, &maps, &count, &capacity,
                    &desc, &map) != 0) goto fail;
        }
    }

    for (int button = 1; button <= button_count; ++button) {
        if (button >= 4 && button <= 7) continue;
        const tact_control_role role =
            tactus_x11_button_to_role((unsigned)button);
        const tactus_control_desc desc = {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = role,
            .usage_page = role != TACT_ROLE_NONE ? 0x09 : 0,
            .native_type = X11_NATIVE_BUTTON,
            .native_code = (uint32_t)button,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = role != TACT_ROLE_NONE ? "X11 Pointer Button"
                                             : "X11 Button",
        };
        const x11_control_map map = {
            .native_type = X11_NATIVE_BUTTON,
            .native_code = (uint32_t)button,
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = role,
        };
        if (x11_add_control(
                &descs, &maps, &count, &capacity, &desc, &map) != 0) {
            goto fail;
        }
        has_pointer_controls = 1;
    }

    for (int i = 0; i < info->num_classes; ++i) {
        const XIAnyClassInfo *any = info->classes[i];
        if (!any || any->type != XIValuatorClass) continue;
        const XIValuatorClassInfo *val = (const XIValuatorClassInfo *)any;

        const XIScrollClassInfo *scroll = NULL;
        if (x11_find_scroll_class(info, val->number, &scroll)) {
            tact_control_role role = TACT_ROLE_NONE;
            const char *name = "Wheel Axis";
            if (scroll->scroll_type == XIScrollTypeVertical) {
                role = TACT_ROLE_WHEEL_Y;
                name = "Wheel Y";
            } else if (scroll->scroll_type == XIScrollTypeHorizontal) {
                role = TACT_ROLE_WHEEL_X;
                name = "Wheel X";
            }
            if (role == TACT_ROLE_NONE) continue;
            const double scale = scroll->increment > 0.0
                ? 120.0 / scroll->increment
                : 1.0;
            const tactus_control_desc desc = {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = role,
                .native_type = X11_NATIVE_VALUATOR,
                .native_code = (uint32_t)val->number,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = name,
                .unit = "120 per detent",
            };
            const x11_control_map map = {
                .native_type = X11_NATIVE_VALUATOR,
                .native_code = (uint32_t)val->number,
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = role,
                .scale = scale,
            };
            if (x11_add_control(
                    &descs, &maps, &count, &capacity,
                    &desc, &map) != 0) goto fail;
            has_pointer_controls = 1;
            continue;
        }

        if (val->mode == XIModeRelative) {
            tact_control_role role = TACT_ROLE_NONE;
            const char *name = "X11 Relative Axis";
            if (val->label) {
                char *label = XGetAtomName(st->dpy, val->label);
                if (label) {
                    if (strcmp(label, "Rel X") == 0 ||
                        strcmp(label, "Pointer X") == 0) {
                        role = TACT_ROLE_POINTER_X;
                        name = "Pointer X";
                    } else if (strcmp(label, "Rel Y") == 0 ||
                               strcmp(label, "Pointer Y") == 0) {
                        role = TACT_ROLE_POINTER_Y;
                        name = "Pointer Y";
                    }
                    XFree(label);
                }
            }
            if (role == TACT_ROLE_NONE &&
                (info->use == XISlavePointer ||
                 info->use == XIFloatingSlave)) {
                if (val->number == 0) {
                    role = TACT_ROLE_POINTER_X;
                    name = "Pointer X";
                } else if (val->number == 1) {
                    role = TACT_ROLE_POINTER_Y;
                    name = "Pointer Y";
                }
            }
            const tactus_control_desc desc = {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = role,
                .native_type = X11_NATIVE_VALUATOR,
                .native_code = (uint32_t)val->number,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = name,
                .unit = "count",
            };
            const x11_control_map map = {
                .native_type = X11_NATIVE_VALUATOR,
                .native_code = (uint32_t)val->number,
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = role,
                .scale = 1.0,
            };
            if (x11_add_control(
                    &descs, &maps, &count, &capacity,
                    &desc, &map) != 0) goto fail;
            if (role == TACT_ROLE_POINTER_X ||
                role == TACT_ROLE_POINTER_Y) {
                has_pointer_controls = 1;
            }
            continue;
        }

        if (val->max <= val->min) continue;
        const int bipolar = val->min < 0.0 && val->max > 0.0;
        const int32_t target_min =
            bipolar ? -TACT_AXIS_FULL_SCALE : 0;
        const int32_t target_max = TACT_AXIS_FULL_SCALE;
        const tactus_control_desc desc = {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = bipolar ? TACT_CONTROL_FLAG_BIPOLAR : 0,
            .native_type = X11_NATIVE_VALUATOR,
            .native_code = (uint32_t)val->number,
            .min_value = target_min,
            .max_value = target_max,
            .neutral_value = 0,
            .name = "X11 Absolute Axis",
            .unit = "normalized",
        };
        const x11_control_map map = {
            .native_type = X11_NATIVE_VALUATOR,
            .native_code = (uint32_t)val->number,
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .logical_min = val->min,
            .logical_max = val->max,
            .target_min = target_min,
            .target_max = target_max,
            .scale = 1.0,
        };
        if (x11_add_control(
                &descs, &maps, &count, &capacity, &desc, &map) != 0) {
            goto fail;
        }
        has_abs = 1;
    }

    if (!has_scroll_v && button_count >= 4) {
        const tactus_control_desc desc = {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_WHEEL_Y,
            .native_type = X11_NATIVE_BUTTON,
            .native_code = 4,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .name = "Wheel Y",
            .unit = "120 per detent",
        };
        const x11_control_map map = {
            .native_type = X11_NATIVE_BUTTON,
            .native_code = 4,
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_WHEEL_Y,
            .scale = 1.0,
        };
        if (x11_add_control(
                &descs, &maps, &count, &capacity, &desc, &map) != 0) goto fail;
        has_pointer_controls = 1;
    }
    if (!has_scroll_h && button_count >= 6) {
        const tactus_control_desc desc = {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_WHEEL_X,
            .native_type = X11_NATIVE_BUTTON,
            .native_code = 6,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .name = "Wheel X",
            .unit = "120 per detent",
        };
        const x11_control_map map = {
            .native_type = X11_NATIVE_BUTTON,
            .native_code = 6,
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_WHEEL_X,
            .scale = 1.0,
        };
        if (x11_add_control(
                &descs, &maps, &count, &capacity, &desc, &map) != 0) goto fail;
        has_pointer_controls = 1;
    }

    if (count == 0 && !has_touch) {
        free(descs);
        free(maps);
        return 0;
    }

    uint32_t class_flags = 0;
    if (has_key_class) class_flags |= TACT_DEVICE_CLASS_KEYBOARD;
    if (has_pointer_controls) class_flags |= TACT_DEVICE_CLASS_POINTER;
    if (has_abs || has_touch) class_flags |= TACT_DEVICE_CLASS_TABLET;
    if (class_flags == 0) class_flags = TACT_DEVICE_CLASS_OTHER;

    uint32_t max_contacts = 0;
    if (has_touch) {
        int contacts = touch_count > 0 ? touch_count : 10;
        if (contacts > (int)TACTUS_MAX_CONTACTS) {
            contacts = (int)TACTUS_MAX_CONTACTS;
        }
        max_contacts = (uint32_t)contacts;
    }

    if (st->device_count == st->device_capacity) {
        const size_t next = st->device_capacity ? st->device_capacity * 2 : 8;
        x11_device *grown = (x11_device *)realloc(
            st->devices, next * sizeof(*grown));
        if (!grown) goto fail;
        st->devices = grown;
        st->device_capacity = next;
    }

    const char *name = info->name && info->name[0] ? info->name : "X11 device";
    const tactus_device_desc desc = {
        .class_flags = class_flags,
        .name = name,
        .controls = descs,
        .control_count = (uint32_t)count,
        .max_contacts = max_contacts,
    };
    tactus_device_token *token = deferred
        ? tactus_backend_register_device_deferred(host, &desc)
        : tactus_backend_register_device(host, &desc);
    free(descs);
    if (!token) {
        free(maps);
        return -1;
    }
    st->devices[st->device_count++] = (x11_device){
        .deviceid = info->deviceid,
        .attachment = info->attachment,
        .has_touch = has_touch,
        .token = token,
        .controls = maps,
        .control_count = count,
        .seen = 1,
    };
    return 0;

fail:
    free(descs);
    free(maps);
    return -1;
}

void x11_remove_device_at(
    const tact_host *host, x11_state *st, size_t index, int unregister) {
    if (index >= st->device_count) return;
    x11_device *dev = &st->devices[index];
    if (unregister && dev->token) {
        tactus_backend_unregister_device(host, dev->token);
    }
    free(dev->controls);
    memset(dev, 0, sizeof(*dev));
    --st->device_count;
    if (index != st->device_count) {
        st->devices[index] = st->devices[st->device_count];
        memset(&st->devices[st->device_count], 0, sizeof(st->devices[0]));
    }
}

int x11_rescan(
    const tact_host *host, x11_state *st, int rebuild_all, int deferred) {
    int count = 0;
    XIDeviceInfo *infos = XIQueryDevice(st->dpy, XIAllDevices, &count);
    if (!infos) return -1;
    int result = 0;

    if (rebuild_all) {
        while (st->device_count > 0) {
            x11_remove_device_at(host, st, st->device_count - 1, 1);
        }
    } else {
        for (size_t i = 0; i < st->device_count; ++i) {
            st->devices[i].seen = 0;
        }
    }

    for (int i = 0; i < count; ++i) {
        const XIDeviceInfo *info = &infos[i];
        if (!rebuild_all) {
            x11_device *existing = x11_find_device(st, info->deviceid);
            if (existing) {
                existing->seen = 1;
                continue;
            }
        }
        if (x11_register_info(host, st, info, deferred) != 0) result = -1;
    }

    if (!rebuild_all) {
        for (size_t i = st->device_count; i > 0; --i) {
            if (!st->devices[i - 1].seen) {
                x11_remove_device_at(host, st, i - 1, 1);
            }
        }
    }

    XIFreeDeviceInfo(infos);
    return result;
}

void x11_free_state(x11_state *st) {
    if (!st) return;
    if (st->xic) XDestroyIC(st->xic);
    if (st->xim) XCloseIM(st->xim);
    if (st->dpy) XCloseDisplay(st->dpy);
    tactus_linux_wake_pipe_close(st->wake_pipe);
    free(st);
}

void x11_init_input_method(x11_state *st) {
    (void)XSetLocaleModifiers("");
    st->xim = XOpenIM(st->dpy, NULL, NULL, NULL);
    if (!st->xim) return;
    const Window root = DefaultRootWindow(st->dpy);
    st->xic = XCreateIC(
        st->xim,
        XNInputStyle, (XIMPreeditNothing | XIMStatusNothing),
        XNClientWindow, root,
        XNFocusWindow, root,
        (char *)NULL);
    if (!st->xic) {
        XCloseIM(st->xim);
        st->xim = NULL;
        return;
    }
    XSetICFocus(st->xic);
}
