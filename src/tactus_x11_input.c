/* SPDX-License-Identifier: MPL-2.0 */
/* X11 input event translation and dispatch. */
#include "tactus_x11_internal.h"


void x11_append_entry(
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

int32_t x11_normalize_absolute(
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

x11_device *x11_event_device(
    x11_state *st, const XIRawEvent *raw) {
    return x11_resolve_device(st, raw->sourceid, raw->deviceid);
}

int x11_key_down(const char keys[32], KeyCode code) {
    const unsigned kc = (unsigned)code;
    if (kc < 8u || kc >= X11_KEYCODE_MAX) return 0;
    return (keys[kc / 8u] & (unsigned char)(1u << (kc % 8u))) != 0;
}

void x11_add_key_modifier(
    Display *dpy, const char keys[32], KeySym sym, unsigned mask,
    unsigned *mods) {
    const KeyCode code = XKeysymToKeycode(dpy, sym);
    if (code && x11_key_down(keys, code)) *mods |= mask;
}

unsigned int x11_modifier_state(x11_state *st) {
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

void x11_emit_utf8(
    const tact_host *host, tactus_device_token *token,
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
            tactus_backend_submit_text(host, token, 0, 0, codepoint);
        }
        i += extra + 1;
    }
}

uint32_t x11_keysym_to_unicode(KeySym keysym) {
    if (keysym >= 0x01000000u && keysym <= 0x0110FFFFu) {
        const uint32_t cp = (uint32_t)keysym & 0x00FFFFFFu;
        if (cp != 0 && !(cp >= 0xD800u && cp <= 0xDFFFu)) return cp;
        return 0;
    }
    if (keysym >= 0x20u && keysym <= 0xFFu) return (uint32_t)keysym;
    return 0;
}

void x11_emit_key_text(
    const tact_host *host, x11_state *st, x11_device *dev, const XIRawEvent *raw) {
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
                host, dev->token, (const unsigned char *)buffer, length);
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
        tactus_backend_submit_text(host, dev->token, 0, 0, unicode);
        return;
    }
    for (int i = 0; i < length; ++i) {
        const unsigned char byte = (unsigned char)buffer[i];
        if (byte != 0) {
            tactus_backend_submit_text(
                host, dev->token, 0, 0, (uint32_t)byte);
        }
    }
}

int32_t x11_normalize_touch_coord(double value, int extent) {
    if (!(value == value) || extent <= 1) return 0;
    if (value <= 0.0) return 0;
    if (value >= (double)extent) return TACT_AXIS_FULL_SCALE;
    const double unit = value / (double)extent;
    return round_to_i32(unit * (double)TACT_AXIS_FULL_SCALE);
}

void x11_handle_touch(
    const tact_host *host, x11_state *st, int evtype, const XIDeviceEvent *event) {
    if (!event || event->detail < 0) return;
    x11_device *dev = x11_resolve_device(st, event->sourceid, event->deviceid);
    if (!dev || !dev->token) return;

    tact_contact_phase phase = TACT_CONTACT_PHASE_UPDATE;
    if (evtype == XI_TouchBegin) {
        phase = TACT_CONTACT_PHASE_BEGIN;
    } else if (evtype == XI_TouchEnd) {
        phase = TACT_CONTACT_PHASE_END;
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
    const tact_contact_event contact = {
        .contact_id = (uint32_t)event->detail,
        .phase = phase,
        .tool = TACT_CONTACT_TOOL_FINGER,
        .x = x11_normalize_touch_coord(x, width),
        .y = x11_normalize_touch_coord(y, height),
        .pressure = TACT_AXIS_FULL_SCALE,
        .tilt_x = 0,
        .tilt_y = 0,
    };
    tactus_backend_submit_contact(host, dev->token, 0, 0, &contact);
}

void handle_xevent(
    const tact_host *host, x11_state *st, XEvent *event) {
    if (event->type != GenericEvent) return;
    if (event->xcookie.extension != st->xi_opcode) return;
    if (!XGetEventData(st->dpy, &event->xcookie)) return;

    const int evtype = event->xcookie.evtype;
    if (evtype == XI_HierarchyChanged) {
        (void)x11_rescan(host, st, 0, 0);
        XFreeEventData(st->dpy, &event->xcookie);
        return;
    }
    if (evtype == XI_DeviceChanged) {
        (void)x11_rescan(host, st, 1, 0);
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
                                TACT_CONTROL_KIND_ABSOLUTE_AXIS) {
                                normalized = x11_normalize_absolute(
                                    value, control);
                                x11_append_entry(
                                    entries, &count, capacity,
                                    control->id, normalized);
                            } else if (control->kind ==
                                       TACT_CONTROL_KIND_RELATIVE_AXIS) {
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
                tactus_backend_submit_frame(
                    host, dev->token, 0, 0, entries, count);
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
                        dev, TACT_ROLE_WHEEL_X);
                    if (wheel &&
                        wheel->native_type == X11_NATIVE_BUTTON) {
                        x11_append_entry(
                            entries, &count, 2, wheel->id, horizontal);
                    }
                }
                if (vertical != 0) {
                    x11_control_map *wheel = x11_find_control_role(
                        dev, TACT_ROLE_WHEEL_Y);
                    if (wheel &&
                        wheel->native_type == X11_NATIVE_BUTTON) {
                        x11_append_entry(
                            entries, &count, 2, wheel->id, vertical);
                    }
                }
                if (count > 0) {
                    tactus_backend_submit_frame(
                        host, dev->token, 0, 0, entries, count);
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
                    tactus_backend_submit_frame(
                        host, dev->token, 0, 0, &entry, 1);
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
                tactus_backend_submit_frame(
                    host, dev->token, 0, 0, &entry, 1);
            }
            if (press) {
                x11_emit_key_text(host, st, dev, raw);
            }
            break;
        }

        case XI_TouchBegin:
        case XI_TouchUpdate:
        case XI_TouchEnd: {
            const XIDeviceEvent *device_event =
                (const XIDeviceEvent *)event->xcookie.data;
            x11_handle_touch(host, st, evtype, device_event);
            break;
        }

        default:
            break;
    }

    XFreeEventData(st->dpy, &event->xcookie);
}
