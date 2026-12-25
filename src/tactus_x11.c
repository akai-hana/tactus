/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux/X11 XInput2 raw input backend.
 *
 * Runs on the input thread with its own Display connection. Selects raw
 * pointer/keyboard events on the root window and blocks in poll() on the X
 * connection plus a wake pipe. Keyboard keycodes map to physical roles using
 * the standard Xorg evdev keycode offset.
 *
 * XI2 2.2 touch events are negotiated when the server supports them and
 * normalized into Tactus contact events (finger, full pressure); on servers
 * without XI2 2.2 the backend falls back to XI2 2.1 and simply receives no
 * touch events. Translated Unicode text is produced from raw key presses
 * using an XIM input context (including dead-key composition where the
 * active input method supports it) with an XLookupString fallback when XIM/XIC
 * creation is unavailable. XI2 has no native gesture protocol and X11 raw
 * input has no generic device output, so TACTUS_CAP_GESTURES and
 * TACTUS_CAP_OUTPUT are not advertised.
 *
 * Focus/capture gating and synthetic neutralization belong to the core.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tactus_internal.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "tactus_linux_map.h"

/* Native identifier namespaces for X11 metadata. */
enum {
    X11_NATIVE_KEYCODE = 1,
    X11_NATIVE_BUTTON = 2,
    X11_NATIVE_VALUATOR = 3
};

/* Dense pointer control ids. */
enum {
    X11_PTR_X = 1,
    X11_PTR_Y = 2,
    X11_PTR_WHEEL_X = 3,
    X11_PTR_WHEEL_Y = 4,
    X11_PTR_BUTTON_LEFT = 5,
    X11_PTR_BUTTON_RIGHT = 6,
    X11_PTR_BUTTON_MIDDLE = 7,
    X11_PTR_BUTTON_BACK = 8,
    X11_PTR_BUTTON_FORWARD = 9
};

#define X11_KEYCODE_MAX 256u

typedef struct x11_control_map {
    uint32_t id;
    uint32_t native_type;
    uint32_t native_code;
    tactus_control_kind kind;
    tactus_control_role role;
    double logical_min;
    double logical_max;
    int32_t target_min;
    int32_t target_max;
    double scale;
} x11_control_map;

typedef struct x11_device {
    int deviceid;
    int attachment; /* master device id for slave devices */
    int has_touch;
    tactus_device_token *token;
    x11_control_map *controls;
    size_t control_count;
    int seen;
} x11_device;

typedef struct x11_state {
    Display *dpy;
    int xi_opcode;
    int xi_minor;
    int touch_supported;
    XIM xim;
    XIC xic;
    int wake_pipe[2];
    _Atomic int wake_pending;
    x11_device *devices;
    size_t device_count;
    size_t device_capacity;
} x11_state;

static int32_t round_to_i32(double value) {
    if (value >= 2147483647.0) return 2147483647;
    if (value <= -2147483648.0) return -2147483648;
    return (int32_t)(value >= 0.0 ? value + 0.5 : value - 0.5);
}

tactus_control_role tactus_x11_button_to_role(unsigned button) {
    switch (button) {
        case 1: return TACTUS_ROLE_POINTER_BUTTON_LEFT;
        case 2: return TACTUS_ROLE_POINTER_BUTTON_MIDDLE;
        case 3: return TACTUS_ROLE_POINTER_BUTTON_RIGHT;
        case 8: return TACTUS_ROLE_POINTER_BUTTON_BACK;
        case 9: return TACTUS_ROLE_POINTER_BUTTON_FORWARD;
        default: return TACTUS_ROLE_NONE;
    }
}

tactus_control_role tactus_x11_keycode_to_role(unsigned keycode) {
    if (keycode < 8u) return TACTUS_ROLE_NONE;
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

static x11_device *x11_find_device(x11_state *st, int deviceid) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i].deviceid == deviceid) return &st->devices[i];
    }
    return NULL;
}

/* Touch/raw events may identify a master device (deviceid) and its slave
 * source (sourceid). Registered slave devices record their attachment so a
 * master id can be resolved back to a slave token when needed. */
static x11_device *x11_find_attached_device(x11_state *st, int masterid) {
    x11_device *fallback = NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        x11_device *dev = &st->devices[i];
        if (dev->attachment != masterid) continue;
        if (dev->has_touch) return dev;
        if (!fallback) fallback = dev;
    }
    return fallback;
}

static x11_device *x11_resolve_device(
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

static x11_control_map *x11_find_control(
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

static x11_control_map *x11_find_control_role(
    x11_device *dev, tactus_control_role role) {
    if (!dev || role == TACTUS_ROLE_NONE) return NULL;
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].role == role) return &dev->controls[i];
    }
    return NULL;
}

static int x11_add_control(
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
    desc.flags &= ~(uint32_t)TACTUS_CONTROL_FLAG_VALUE_VALID;
    (*descs)[*count] = desc;
    (*maps)[*count] = map;
    ++*count;
    return 0;
}

static int x11_find_scroll_class(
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

static int x11_register_info(
    tactus *core, x11_state *st, const XIDeviceInfo *info, int deferred) {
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
            const tactus_control_role role =
                tactus_x11_keycode_to_role(keycode);
            if (role == TACTUS_ROLE_NONE) continue;
            const tactus_control_desc desc = {
                .kind = TACTUS_CONTROL_KIND_BUTTON,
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
                .kind = TACTUS_CONTROL_KIND_BUTTON,
                .role = role,
            };
            if (x11_add_control(
                    &descs, &maps, &count, &capacity,
                    &desc, &map) != 0) goto fail;
        }
    }

    for (int button = 1; button <= button_count; ++button) {
        if (button >= 4 && button <= 7) continue;
        const tactus_control_role role =
            tactus_x11_button_to_role((unsigned)button);
        const tactus_control_desc desc = {
            .kind = TACTUS_CONTROL_KIND_BUTTON,
            .role = role,
            .usage_page = role != TACTUS_ROLE_NONE ? 0x09 : 0,
            .native_type = X11_NATIVE_BUTTON,
            .native_code = (uint32_t)button,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = role != TACTUS_ROLE_NONE ? "X11 Pointer Button"
                                             : "X11 Button",
        };
        const x11_control_map map = {
            .native_type = X11_NATIVE_BUTTON,
            .native_code = (uint32_t)button,
            .kind = TACTUS_CONTROL_KIND_BUTTON,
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
            tactus_control_role role = TACTUS_ROLE_NONE;
            const char *name = "Wheel Axis";
            if (scroll->scroll_type == XIScrollTypeVertical) {
                role = TACTUS_ROLE_WHEEL_Y;
                name = "Wheel Y";
            } else if (scroll->scroll_type == XIScrollTypeHorizontal) {
                role = TACTUS_ROLE_WHEEL_X;
                name = "Wheel X";
            }
            if (role == TACTUS_ROLE_NONE) continue;
            const double scale = scroll->increment > 0.0
                ? 120.0 / scroll->increment
                : 1.0;
            const tactus_control_desc desc = {
                .kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS,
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
                .kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS,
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
            tactus_control_role role = TACTUS_ROLE_NONE;
            const char *name = "X11 Relative Axis";
            if (val->label) {
                char *label = XGetAtomName(st->dpy, val->label);
                if (label) {
                    if (strcmp(label, "Rel X") == 0 ||
                        strcmp(label, "Pointer X") == 0) {
                        role = TACTUS_ROLE_POINTER_X;
                        name = "Pointer X";
                    } else if (strcmp(label, "Rel Y") == 0 ||
                               strcmp(label, "Pointer Y") == 0) {
                        role = TACTUS_ROLE_POINTER_Y;
                        name = "Pointer Y";
                    }
                    XFree(label);
                }
            }
            if (role == TACTUS_ROLE_NONE &&
                (info->use == XISlavePointer ||
                 info->use == XIFloatingSlave)) {
                if (val->number == 0) {
                    role = TACTUS_ROLE_POINTER_X;
                    name = "Pointer X";
                } else if (val->number == 1) {
                    role = TACTUS_ROLE_POINTER_Y;
                    name = "Pointer Y";
                }
            }
            const tactus_control_desc desc = {
                .kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS,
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
                .kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS,
                .role = role,
                .scale = 1.0,
            };
            if (x11_add_control(
                    &descs, &maps, &count, &capacity,
                    &desc, &map) != 0) goto fail;
            if (role == TACTUS_ROLE_POINTER_X ||
                role == TACTUS_ROLE_POINTER_Y) {
                has_pointer_controls = 1;
            }
            continue;
        }

        if (val->max <= val->min) continue;
        const int bipolar = val->min < 0.0 && val->max > 0.0;
        const int32_t target_min =
            bipolar ? -TACTUS_AXIS_FULL_SCALE : 0;
        const int32_t target_max = TACTUS_AXIS_FULL_SCALE;
        const tactus_control_desc desc = {
            .kind = TACTUS_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = bipolar ? TACTUS_CONTROL_FLAG_BIPOLAR : 0,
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
            .kind = TACTUS_CONTROL_KIND_ABSOLUTE_AXIS,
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
            .kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACTUS_ROLE_WHEEL_Y,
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
            .kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACTUS_ROLE_WHEEL_Y,
            .scale = 1.0,
        };
        if (x11_add_control(
                &descs, &maps, &count, &capacity, &desc, &map) != 0) goto fail;
        has_pointer_controls = 1;
    }
    if (!has_scroll_h && button_count >= 6) {
        const tactus_control_desc desc = {
            .kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACTUS_ROLE_WHEEL_X,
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
            .kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACTUS_ROLE_WHEEL_X,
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
    if (has_key_class) class_flags |= TACTUS_DEVICE_CLASS_KEYBOARD;
    if (has_pointer_controls) class_flags |= TACTUS_DEVICE_CLASS_POINTER;
    if (has_abs || has_touch) class_flags |= TACTUS_DEVICE_CLASS_TABLET;
    if (class_flags == 0) class_flags = TACTUS_DEVICE_CLASS_OTHER;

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
        ? tactus_core_register_device_deferred(core, &desc)
        : tactus_core_register_device(core, &desc);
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

static void x11_remove_device_at(
    tactus *core, x11_state *st, size_t index, int unregister) {
    if (index >= st->device_count) return;
    x11_device *dev = &st->devices[index];
    if (unregister && dev->token) {
        tactus_core_unregister_device(core, dev->token);
    }
    free(dev->controls);
    memset(dev, 0, sizeof(*dev));
    --st->device_count;
    if (index != st->device_count) {
        st->devices[index] = st->devices[st->device_count];
        memset(&st->devices[st->device_count], 0, sizeof(st->devices[0]));
    }
}

static int x11_rescan(
    tactus *core, x11_state *st, int rebuild_all, int deferred) {
    int count = 0;
    XIDeviceInfo *infos = XIQueryDevice(st->dpy, XIAllDevices, &count);
    if (!infos) return -1;
    int result = 0;

    if (rebuild_all) {
        while (st->device_count > 0) {
            x11_remove_device_at(core, st, st->device_count - 1, 1);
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
        if (x11_register_info(core, st, info, deferred) != 0) result = -1;
    }

    if (!rebuild_all) {
        for (size_t i = st->device_count; i > 0; --i) {
            if (!st->devices[i - 1].seen) {
                x11_remove_device_at(core, st, i - 1, 1);
            }
        }
    }

    XIFreeDeviceInfo(infos);
    return result;
}

static void x11_free_state(x11_state *st) {
    if (!st) return;
    if (st->xic) XDestroyIC(st->xic);
    if (st->xim) XCloseIM(st->xim);
    if (st->dpy) XCloseDisplay(st->dpy);
    if (st->wake_pipe[0] >= 0) close(st->wake_pipe[0]);
    if (st->wake_pipe[1] >= 0) close(st->wake_pipe[1]);
    free(st);
}

static void x11_init_input_method(x11_state *st) {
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

static int x11_start(tactus *core, char *err, size_t err_cap) {
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        snprintf(err, err_cap, "X11: cannot open display (%s)", XDisplayName(NULL));
        return -1;
    }

    int opcode = 0, event = 0, error = 0;
    if (!XQueryExtension(dpy, "XInputExtension", &opcode, &event, &error)) {
        snprintf(err, err_cap, "X11: XInput extension unavailable");
        XCloseDisplay(dpy);
        return -1;
    }

    /* Prefer XI 2.2 for touch events; fall back to XI 2.1 for raw input when
     * the server does not support 2.2. Raw events are delivered regardless of
     * grabs, including the pointer grab a game uses to capture the cursor on
     * its own X connection. */
    int major = 2, minor = 2;
    Status xi_status = XIQueryVersion(dpy, &major, &minor);
    int touch_supported = 0;
    if (xi_status == Success && major == 2 && minor >= 2) {
        touch_supported = 1;
    } else if (xi_status == Success && major == 2 && minor == 1) {
        touch_supported = 0;
    } else {
        major = 2;
        minor = 1;
        xi_status = XIQueryVersion(dpy, &major, &minor);
        if (xi_status != Success || major != 2 || minor < 1) {
            snprintf(err, err_cap, "X11: XInput2 2.1 unavailable");
            XCloseDisplay(dpy);
            return -1;
        }
        touch_supported = minor >= 2;
    }

    x11_state *st = (x11_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "X11: state allocation failed");
        XCloseDisplay(dpy);
        return -1;
    }
    st->dpy = dpy;
    st->xi_opcode = opcode;
    st->xi_minor = minor;
    st->touch_supported = touch_supported;
    st->wake_pipe[0] = -1;
    st->wake_pipe[1] = -1;
    atomic_init(&st->wake_pending, 0);

    if (pipe(st->wake_pipe) != 0) {
        snprintf(err, err_cap, "X11: cannot create wake pipe");
        free(st);
        XCloseDisplay(dpy);
        return -1;
    }
    for (int i = 0; i < 2; ++i) {
        const int flags = fcntl(st->wake_pipe[i], F_GETFL, 0);
        if (flags >= 0) {
            (void)fcntl(st->wake_pipe[i], F_SETFL, flags | O_NONBLOCK);
        }
        const int fdflags = fcntl(st->wake_pipe[i], F_GETFD, 0);
        if (fdflags >= 0) {
            (void)fcntl(st->wake_pipe[i], F_SETFD, fdflags | FD_CLOEXEC);
        }
    }

    unsigned char mask_bits[XIMaskLen(XI_LASTEVENT)];
    memset(mask_bits, 0, sizeof(mask_bits));
    XISetMask(mask_bits, XI_RawMotion);
    XISetMask(mask_bits, XI_RawButtonPress);
    XISetMask(mask_bits, XI_RawButtonRelease);
    XISetMask(mask_bits, XI_RawKeyPress);
    XISetMask(mask_bits, XI_RawKeyRelease);
    XISetMask(mask_bits, XI_HierarchyChanged);
    XISetMask(mask_bits, XI_DeviceChanged);
    if (st->touch_supported) {
        /* Touch events are emitted by master devices; XIAllDevices covers
         * masters and slaves while preserving the existing raw selection. */
        XISetMask(mask_bits, XI_TouchBegin);
        XISetMask(mask_bits, XI_TouchUpdate);
        XISetMask(mask_bits, XI_TouchEnd);
    }

    XIEventMask event_mask = {
        .deviceid = XIAllDevices,
        .mask_len = (int)sizeof(mask_bits),
        .mask = mask_bits,
    };
    if (XISelectEvents(dpy, DefaultRootWindow(dpy), &event_mask, 1) !=
        Success) {
        snprintf(err, err_cap, "X11: cannot select XI2 raw events");
        x11_free_state(st);
        return -1;
    }
    x11_init_input_method(st);
    XSync(dpy, False);

    if (x11_rescan(core, st, 1, 1) != 0) {
        snprintf(err, err_cap, "X11: device enumeration failed");
        while (st->device_count > 0) {
            x11_device *device = &st->devices[st->device_count - 1];
            if (device->token) tactus_core_discard_device(core, device->token);
            free(device->controls);
            memset(device, 0, sizeof(*device));
            --st->device_count;
        }
        free(st->devices);
        st->devices = NULL;
        x11_free_state(st);
        return -1;
    }
    for (size_t i = 0; i < st->device_count; ++i) {
        tactus_core_publish_device_added(core, st->devices[i].token);
    }

    core->backend = st;
    return 0;
}

static void x11_stop(tactus *core) {
    x11_state *st = (x11_state *)core->backend;
    if (!st) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        free(st->devices[i].controls);
    }
    free(st->devices);
    st->devices = NULL;
    x11_free_state(st);
    core->backend = NULL;
}

static void x11_wake(tactus *core) {
    x11_state *st = (x11_state *)core->backend;
    if (!st || st->wake_pipe[1] < 0) return;
    if (atomic_exchange_explicit(&st->wake_pending, 1, memory_order_acq_rel) != 0) {
        return;
    }
    const unsigned char byte = 1;
    while (write(st->wake_pipe[1], &byte, 1) < 0 && errno == EINTR) {}
}

static void x11_drain_pipe(x11_state *st) {
    unsigned char buf[64];
    while (read(st->wake_pipe[0], buf, sizeof(buf)) > 0) {}
}

static int x11_take_wake(x11_state *st) {
    if (!atomic_load_explicit(&st->wake_pending, memory_order_acquire)) {
        return 0;
    }
    if (!atomic_exchange_explicit(&st->wake_pending, 0, memory_order_acq_rel)) {
        return 0;
    }
    x11_drain_pipe(st);
    return 1;
}

static void x11_drain_wake(x11_state *st) {
    (void)atomic_exchange_explicit(&st->wake_pending, 0, memory_order_acq_rel);
    x11_drain_pipe(st);
}

static void handle_xevent(tactus *core, x11_state *st, XEvent *event);

static void x11_flush(tactus *core) {
    x11_state *st = (x11_state *)core->backend;
    if (!st || !st->dpy) return;

    XSync(st->dpy, False);
    while (XPending(st->dpy) > 0) {
        XEvent event;
        XNextEvent(st->dpy, &event);
        if (event.type != GenericEvent) continue;
        if (event.xcookie.extension != st->xi_opcode) continue;
        const int evtype = event.xcookie.evtype;
        if (evtype == XI_HierarchyChanged ||
            evtype == XI_DeviceChanged) {
            handle_xevent(core, st, &event);
        }
    }
    x11_drain_wake(st);
}

static void x11_append_entry(
    tactus_frame_entry *entries, size_t *count, size_t capacity,
    uint32_t control_id, int32_t value) {
    if (control_id == 0 || *count >= capacity) return;
    entries[*count] = (tactus_frame_entry){
        .control_id = control_id,
        .value = value,
        .flags = 0,
    };
    ++*count;
}

static int32_t x11_normalize_absolute(
    double value, const x11_control_map *control) {
    const double span = control->logical_max - control->logical_min;
    if (!(span > 0.0)) return 0;
    double unit = (value - control->logical_min) / span;
    if (unit != unit) return 0;
    if (unit <= 0.0) unit = 0.0;
    if (unit >= 1.0) unit = 1.0;
    const double target =
        (double)control->target_min +
        unit * (double)(control->target_max - control->target_min);
    return round_to_i32(target);
}

static x11_device *x11_event_device(
    x11_state *st, const XIRawEvent *raw) {
    return x11_resolve_device(st, raw->sourceid, raw->deviceid);
}

static int x11_key_down(const char keys[32], KeyCode code) {
    const unsigned kc = (unsigned)code;
    if (kc < 8u || kc >= X11_KEYCODE_MAX) return 0;
    return (keys[kc / 8u] & (unsigned char)(1u << (kc % 8u))) != 0;
}

static void x11_add_key_modifier(
    Display *dpy, const char keys[32], KeySym sym, unsigned mask,
    unsigned *mods) {
    const KeyCode code = XKeysymToKeycode(dpy, sym);
    if (code && x11_key_down(keys, code)) *mods |= mask;
}

static unsigned int x11_modifier_state(x11_state *st) {
    XkbStateRec xkb;
    memset(&xkb, 0, sizeof(xkb));
    if (XkbGetState(st->dpy, XkbUseCoreKbd, &xkb) == Success) {
        unsigned int mods = (unsigned int)xkb.mods & 0xFFu;
        mods |= ((unsigned int)xkb.group & 0x3u) << 13;
        return mods;
    }

    char keys[32];
    memset(keys, 0, sizeof(keys));
    XQueryKeymap(st->dpy, keys);
    unsigned int mods = 0;
    x11_add_key_modifier(st->dpy, keys, XK_Shift_L, ShiftMask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Shift_R, ShiftMask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Caps_Lock, LockMask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Control_L, ControlMask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Control_R, ControlMask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Alt_L, Mod1Mask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Alt_R, Mod1Mask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Num_Lock, Mod2Mask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Super_L, Mod4Mask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Super_R, Mod4Mask, &mods);
    x11_add_key_modifier(
        st->dpy, keys, XK_ISO_Level3_Shift, Mod5Mask, &mods);
    x11_add_key_modifier(st->dpy, keys, XK_Mode_switch, Mod5Mask, &mods);
    return mods;
}

static void x11_emit_utf8(
    tactus *core, tactus_device_token *token,
    const unsigned char *text, int length) {
    int i = 0;
    while (i < length) {
        const unsigned char first = text[i];
        uint32_t codepoint = 0;
        int extra = 0;
        if (first < 0x80u) {
            codepoint = first;
        } else if ((first & 0xE0u) == 0xC0u) {
            codepoint = first & 0x1Fu;
            extra = 1;
        } else if ((first & 0xF0u) == 0xE0u) {
            codepoint = first & 0x0Fu;
            extra = 2;
        } else if ((first & 0xF8u) == 0xF0u) {
            codepoint = first & 0x07u;
            extra = 3;
        } else {
            ++i;
            continue;
        }
        if (i + extra >= length) break;
        int valid = 1;
        for (int k = 1; k <= extra; ++k) {
            const unsigned char next = text[i + k];
            if ((next & 0xC0u) != 0x80u) {
                valid = 0;
                break;
            }
            codepoint = (codepoint << 6) | (uint32_t)(next & 0x3Fu);
        }
        if (!valid) {
            ++i;
            continue;
        }
        if ((extra == 1 && codepoint < 0x80u) ||
            (extra == 2 && codepoint < 0x800u) ||
            (extra == 3 && codepoint < 0x10000u) ||
            codepoint > 0x10FFFFu ||
            (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
            i += extra + 1;
            continue;
        }
        if (codepoint != 0) {
            tactus_core_submit_text(core, token, 0, 0, codepoint);
        }
        i += extra + 1;
    }
}

static uint32_t x11_keysym_to_unicode(KeySym keysym) {
    if (keysym >= 0x01000000u && keysym <= 0x0110FFFFu) {
        const uint32_t cp = (uint32_t)keysym & 0x00FFFFFFu;
        if (cp != 0 && !(cp >= 0xD800u && cp <= 0xDFFFu)) return cp;
        return 0;
    }
    if (keysym >= 0x20u && keysym <= 0xFFu) return (uint32_t)keysym;
    return 0;
}

static void x11_emit_key_text(
    tactus *core, x11_state *st, x11_device *dev, const XIRawEvent *raw) {
    if (!dev || !dev->token) return;
    const unsigned keycode = ((unsigned)raw->detail) & (X11_KEYCODE_MAX - 1u);
    if (keycode == 0) return;

    XEvent xev;
    memset(&xev, 0, sizeof(xev));
    const Window root = DefaultRootWindow(st->dpy);
    xev.xkey.type = KeyPress;
    xev.xkey.display = st->dpy;
    xev.xkey.window = root;
    xev.xkey.root = root;
    xev.xkey.subwindow = None;
    xev.xkey.time = (Time)raw->time;
    xev.xkey.state = x11_modifier_state(st);
    xev.xkey.keycode = keycode;
    xev.xkey.same_screen = True;

    if (st->xic) {
        if (XFilterEvent(&xev, None)) return;
        char stack_buffer[128];
        char *buffer = stack_buffer;
        size_t capacity = sizeof(stack_buffer);
        KeySym keysym = NoSymbol;
        Status status = XLookupNone;
        int length = 0;
        for (int attempt = 0; attempt < 2; ++attempt) {
            status = XLookupNone;
            length = Xutf8LookupString(
                st->xic, &xev.xkey, buffer, (int)capacity,
                &keysym, &status);
            if (status != XBufferOverflow) break;
            if (length <= 0 || length > 1024 * 1024) {
                length = 0;
                break;
            }
            if (buffer != stack_buffer) free(buffer);
            buffer = (char *)malloc((size_t)length + 1u);
            if (!buffer) {
                length = 0;
                break;
            }
            capacity = (size_t)length + 1u;
        }
        if (length > 0 &&
            (status == XLookupChars || status == XLookupBoth)) {
            x11_emit_utf8(
                core, dev->token, (const unsigned char *)buffer, length);
        }
        if (buffer != stack_buffer) free(buffer);
        return;
    }

    /* XIM/XIC creation failed: keep plain key translation via XLookupString;
     * dead-key composition is unavailable in this fallback path. */
    char buffer[64];
    KeySym keysym = NoSymbol;
    const int length = XLookupString(
        &xev.xkey, buffer, (int)sizeof(buffer), &keysym, NULL);
    const uint32_t unicode = x11_keysym_to_unicode(keysym);
    if (unicode != 0) {
        tactus_core_submit_text(core, dev->token, 0, 0, unicode);
        return;
    }
    for (int i = 0; i < length; ++i) {
        const unsigned char byte = (unsigned char)buffer[i];
        if (byte != 0) {
            tactus_core_submit_text(
                core, dev->token, 0, 0, (uint32_t)byte);
        }
    }
}

static int32_t x11_normalize_touch_coord(double value, int extent) {
    if (!(value == value) || extent <= 1) return 0;
    if (value <= 0.0) return 0;
    if (value >= (double)extent) return TACTUS_AXIS_FULL_SCALE;
    const double unit = value / (double)extent;
    return round_to_i32(unit * (double)TACTUS_AXIS_FULL_SCALE);
}

static void x11_handle_touch(
    tactus *core, x11_state *st, int evtype, const XIDeviceEvent *event) {
    if (!event || event->detail < 0) return;
    x11_device *dev = x11_resolve_device(st, event->sourceid, event->deviceid);
    if (!dev || !dev->token) return;

    tactus_contact_phase phase = TACTUS_CONTACT_PHASE_UPDATE;
    if (evtype == XI_TouchBegin) {
        phase = TACTUS_CONTACT_PHASE_BEGIN;
    } else if (evtype == XI_TouchEnd) {
        phase = TACTUS_CONTACT_PHASE_END;
    }

    double x = event->root_x;
    double y = event->root_y;
    if (!(x == x) || !(y == y) ||
        (x == 0.0 && y == 0.0 &&
         (event->event_x != 0.0 || event->event_y != 0.0))) {
        x = event->event_x;
        y = event->event_y;
    }
    const int screen = DefaultScreen(st->dpy);
    const int width = DisplayWidth(st->dpy, screen);
    const int height = DisplayHeight(st->dpy, screen);
    const tactus_contact_event contact = {
        .contact_id = (uint32_t)event->detail,
        .phase = phase,
        .tool = TACTUS_CONTACT_TOOL_FINGER,
        .x = x11_normalize_touch_coord(x, width),
        .y = x11_normalize_touch_coord(y, height),
        .pressure = TACTUS_AXIS_FULL_SCALE,
        .tilt_x = 0,
        .tilt_y = 0,
    };
    tactus_core_submit_contact(core, dev->token, 0, 0, &contact);
}

static void handle_xevent(tactus *core, x11_state *st, XEvent *event) {
    if (event->type != GenericEvent) return;
    if (event->xcookie.extension != st->xi_opcode) return;
    if (!XGetEventData(st->dpy, &event->xcookie)) return;

    const int evtype = event->xcookie.evtype;
    if (evtype == XI_HierarchyChanged) {
        (void)x11_rescan(core, st, 0, 0);
        XFreeEventData(st->dpy, &event->xcookie);
        return;
    }
    if (evtype == XI_DeviceChanged) {
        (void)x11_rescan(core, st, 1, 0);
        XFreeEventData(st->dpy, &event->xcookie);
        return;
    }

    switch (evtype) {
        case XI_RawMotion: {
            const XIRawEvent *raw = (const XIRawEvent *)event->xcookie.data;
            x11_device *dev = x11_event_device(st, raw);
            if (!dev) break;
            const XIValuatorState *valuators = &raw->valuators;
            size_t capacity = 0;
            if (valuators->mask && valuators->mask_len > 0) {
                if ((size_t)valuators->mask_len > SIZE_MAX / 8u) break;
                capacity = (size_t)valuators->mask_len * 8u;
            }
            tactus_frame_entry *entries = capacity
                ? (tactus_frame_entry *)calloc(
                      capacity, sizeof(*entries))
                : NULL;
            if (capacity > 0 && !entries) break;
            size_t count = 0;
            int value_index = 0;

            if (valuators->mask) {
                for (int byte = 0; byte < valuators->mask_len; ++byte) {
                    const unsigned bits = valuators->mask[byte];
                    if (bits == 0) continue;
                    for (int bit = 0; bit < 8; ++bit) {
                        if ((bits & (1u << bit)) == 0) continue;
                        const int axis = byte * 8 + bit;
                        double value = 0.0;
                        if (raw->raw_values) {
                            value = raw->raw_values[value_index];
                        } else if (valuators->values) {
                            value = valuators->values[value_index];
                        }
                        const x11_control_map *control = x11_find_control(
                            dev, X11_NATIVE_VALUATOR, (uint32_t)axis);
                        if (control) {
                            int32_t normalized = 0;
                            if (control->kind ==
                                TACTUS_CONTROL_KIND_ABSOLUTE_AXIS) {
                                normalized = x11_normalize_absolute(
                                    value, control);
                                x11_append_entry(
                                    entries, &count, capacity,
                                    control->id, normalized);
                            } else if (control->kind ==
                                       TACTUS_CONTROL_KIND_RELATIVE_AXIS) {
                                normalized = round_to_i32(
                                    value * control->scale);
                                if (normalized != 0) {
                                    x11_append_entry(
                                        entries, &count, capacity,
                                        control->id, normalized);
                                }
                            }
                        }
                        ++value_index;
                    }
                }
            }
            if (count > 0) {
                tactus_core_submit_frame(
                    core, dev->token, 0, 0, entries, count);
            }
            free(entries);
            break;
        }

        case XI_RawButtonPress:
        case XI_RawButtonRelease: {
            const XIRawEvent *raw = (const XIRawEvent *)event->xcookie.data;
            x11_device *dev = x11_event_device(st, raw);
            if (!dev) break;
            const int press = evtype == XI_RawButtonPress;
            const unsigned detail = (unsigned)raw->detail;
            int32_t vertical = 0;
            int32_t horizontal = 0;
            if (tactus_x11_button_to_wheel(detail, &vertical, &horizontal)) {
                if (!press) break;
                tactus_frame_entry entries[2];
                size_t count = 0;
                if (horizontal != 0) {
                    x11_control_map *wheel = x11_find_control_role(
                        dev, TACTUS_ROLE_WHEEL_X);
                    if (wheel &&
                        wheel->native_type == X11_NATIVE_BUTTON) {
                        x11_append_entry(
                            entries, &count, 2, wheel->id, horizontal);
                    }
                }
                if (vertical != 0) {
                    x11_control_map *wheel = x11_find_control_role(
                        dev, TACTUS_ROLE_WHEEL_Y);
                    if (wheel &&
                        wheel->native_type == X11_NATIVE_BUTTON) {
                        x11_append_entry(
                            entries, &count, 2, wheel->id, vertical);
                    }
                }
                if (count > 0) {
                    tactus_core_submit_frame(
                        core, dev->token, 0, 0, entries, count);
                }
            } else {
                const x11_control_map *control = x11_find_control(
                    dev, X11_NATIVE_BUTTON, detail);
                if (control) {
                    const tactus_frame_entry entry = {
                        .control_id = control->id,
                        .value = press ? 1 : 0,
                        .flags = 0,
                    };
                    tactus_core_submit_frame(
                        core, dev->token, 0, 0, &entry, 1);
                }
            }
            break;
        }

        case XI_RawKeyPress:
        case XI_RawKeyRelease: {
            const XIRawEvent *raw = (const XIRawEvent *)event->xcookie.data;
            x11_device *dev = x11_event_device(st, raw);
            if (!dev) break;
            const int press = evtype == XI_RawKeyPress;
            const unsigned keycode =
                ((unsigned)raw->detail) & (X11_KEYCODE_MAX - 1u);
            const x11_control_map *control = x11_find_control(
                dev, X11_NATIVE_KEYCODE, keycode);
            if (control) {
                const tactus_frame_entry entry = {
                    .control_id = control->id,
                    .value = press ? 1 : 0,
                    .flags = 0,
                };
                tactus_core_submit_frame(
                    core, dev->token, 0, 0, &entry, 1);
            }
            if (press) {
                x11_emit_key_text(core, st, dev, raw);
            }
            break;
        }

        case XI_TouchBegin:
        case XI_TouchUpdate:
        case XI_TouchEnd: {
            const XIDeviceEvent *device_event =
                (const XIDeviceEvent *)event->xcookie.data;
            x11_handle_touch(core, st, evtype, device_event);
            break;
        }

        default:
            break;
    }

    XFreeEventData(st->dpy, &event->xcookie);
}

static void x11_wait(tactus *core) {
    x11_state *st = (x11_state *)core->backend;
    if (!st) return;

    for (;;) {
        if (tactus_internal_stopping(core)) return;
        if (x11_take_wake(st)) return;

        if (XPending(st->dpy) > 0) {
            while (XPending(st->dpy) > 0) {
                if (tactus_internal_stopping(core)) return;
                if (x11_take_wake(st)) return;
                XEvent event;
                XNextEvent(st->dpy, &event);
                handle_xevent(core, st, &event);
            }
            return;
        }

        struct pollfd fds[2] = {
            {
                .fd = ConnectionNumber(st->dpy),
                .events = POLLIN,
                .revents = 0,
            },
            {
                .fd = st->wake_pipe[0],
                .events = POLLIN,
                .revents = 0,
            },
        };

        const int rc = poll(fds, 2, -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (fds[1].revents & POLLIN) {
            x11_drain_wake(st);
            return;
        }
        if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
        if (fds[0].revents & POLLIN) continue;
        if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
    }
}

const tactus_backend_ops tactus_x11_ops = {
    .name = "x11-xinput2",
    /* XI2 2.2 touch contacts and XIM/XLookupString text are implemented;
     * XI2 has no native gesture protocol here, and raw X11 input provides no
     * generic device output. */
    .flags = TACTUS_CAP_HOTPLUG | TACTUS_CAP_CONTACTS | TACTUS_CAP_TEXT,
    .start = x11_start,
    .stop = x11_stop,
    .wake = x11_wake,
    .flush = x11_flush,
    .wait = x11_wait,
};
