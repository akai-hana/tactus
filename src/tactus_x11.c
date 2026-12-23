/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux/X11 XInput2 raw input backend.
 *
 * Runs on the input thread with its own Display connection. Selects raw
 * pointer/keyboard events on the root window and blocks in poll() on the X
 * connection plus a wake pipe. Focus/capture gating and synthetic releases
 * belong to the core.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tactus_internal.h"

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/keysym.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define X11_DEVICE_CACHE_SIZE 32u
#define X11_KEY_CACHE_GROUPS 4u
#define X11_KEY_CACHE_KEYCODES 256u
#define X11_KEY_CACHE_INVALID 0xFFu

_Static_assert(TACTUS_KEY_COUNT < X11_KEY_CACHE_INVALID,
               "tactus_key must fit in the X11 key cache");

typedef struct x11_device_mode {
    int device_id;
    unsigned absolute_axes; /* bit 0 = axis 0, bit 1 = axis 1 */
    int valid;
} x11_device_mode;

typedef struct x11_state {
    Display *dpy;
    int xi_opcode;
    int xkb_event_base; /* -1 when XKB events are unavailable */
    int wake_pipe[2];
    _Atomic int wake_pending;

    /* Active XKB group and lazy keycode-to-tactus_key cache. */
    unsigned group;
    unsigned char key_cache[X11_KEY_CACHE_GROUPS][X11_KEY_CACHE_KEYCODES];

    x11_device_mode device_modes[X11_DEVICE_CACHE_SIZE];
    size_t device_mode_count;
    size_t device_mode_next;
} x11_state;

static int32_t round_to_i32(double value) {
    if (value >= 2147483647.0) return 2147483647;
    if (value <= -2147483648.0) return -2147483648;
    return (int32_t)(value >= 0.0 ? value + 0.5 : value - 0.5);
}

static void x11_clear_key_cache(x11_state *st) {
    memset(st->key_cache, X11_KEY_CACHE_INVALID, sizeof(st->key_cache));
}

static unsigned x11_query_group(Display *dpy) {
    XkbStateRec state;
    if (XkbGetState(dpy, XkbUseCoreKbd, &state) == Success) {
        return (unsigned)state.group;
    }
    return 0;
}

static void x11_update_keyboard_state(x11_state *st, const XEvent *event) {
    if (st->xkb_event_base >= 0 &&
        event->type == st->xkb_event_base + XkbEventCode) {
        const XkbEvent *xkb = (const XkbEvent *)event;
        if (xkb->any.xkb_type == XkbStateNotify) {
            st->group = (unsigned)xkb->state.group;
        } else if (xkb->any.xkb_type == XkbMapNotify) {
            x11_clear_key_cache(st);
        }
    } else if (event->type == MappingNotify) {
        x11_clear_key_cache(st);
    }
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

    /* XI 2.1 delivers raw events regardless of grabs, including the pointer
     * grab a game uses to capture the cursor on its own X connection. */
    int major = 2, minor = 1;
    if (XIQueryVersion(dpy, &major, &minor) != Success ||
        major < 2 || (major == 2 && minor < 1)) {
        snprintf(err, err_cap, "X11: XInput2 2.1 unavailable");
        XCloseDisplay(dpy);
        return -1;
    }

    int xkb_event_base = -1;
    int xkb_opcode = 0, xkb_error = 0;
    int xkb_major = XkbMajorVersion;
    int xkb_minor = XkbMinorVersion;
    if (XkbQueryExtension(dpy, &xkb_opcode, &xkb_event_base, &xkb_error,
                          &xkb_major, &xkb_minor)) {
        /* Track active layout group changes without per-key server roundtrips. */
        XkbSelectEvents(
            dpy,
            XkbUseCoreKbd,
            XkbStateNotifyMask | XkbMapNotifyMask,
            XkbStateNotifyMask | XkbMapNotifyMask);
        XkbSelectEventDetails(
            dpy,
            XkbUseCoreKbd,
            XkbStateNotify,
            XkbAllStateComponentsMask,
            XkbGroupStateMask);
        XkbSelectEventDetails(
            dpy,
            XkbUseCoreKbd,
            XkbMapNotify,
            XkbAllMapComponentsMask,
            XkbAllMapComponentsMask);
    } else {
        xkb_event_base = -1;
    }

    x11_state *st = (x11_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "X11: state allocation failed");
        XCloseDisplay(dpy);
        return -1;
    }
    st->dpy = dpy;
    st->xi_opcode = opcode;
    st->xkb_event_base = xkb_event_base;
    st->wake_pipe[0] = -1;
    st->wake_pipe[1] = -1;
    st->group = xkb_event_base >= 0 ? x11_query_group(dpy) : 0;
    x11_clear_key_cache(st);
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
    XISetMask(mask_bits, XI_DeviceChanged);

    XIEventMask event_mask = {
        .deviceid = XIAllMasterDevices,
        .mask_len = (int)sizeof(mask_bits),
        .mask = mask_bits,
    };
    XISelectEvents(dpy, DefaultRootWindow(dpy), &event_mask, 1);
    XSync(dpy, False);

    core->backend = st;
    return 0;
}

static void x11_stop(tactus *core) {
    x11_state *st = (x11_state *)core->backend;
    if (!st) return;
    if (st->dpy) XCloseDisplay(st->dpy);
    if (st->wake_pipe[0] >= 0) close(st->wake_pipe[0]);
    if (st->wake_pipe[1] >= 0) close(st->wake_pipe[1]);
    free(st);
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

static void x11_flush(tactus *core) {
    x11_state *st = (x11_state *)core->backend;
    if (!st || !st->dpy) return;

    XSync(st->dpy, False);
    while (XPending(st->dpy) > 0) {
        XEvent event;
        XNextEvent(st->dpy, &event);
        /* Keep keyboard state current even though raw input is discarded. */
        x11_update_keyboard_state(st, &event);
    }
    st->device_mode_count = 0;
    st->device_mode_next = 0;
    x11_drain_wake(st);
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

unsigned tactus_x11_button_to_key(unsigned button) {
    switch (button) {
        case 1: return TACTUS_KEY_MOUSE_LEFT;
        case 2: return TACTUS_KEY_MOUSE_MIDDLE;
        case 3: return TACTUS_KEY_MOUSE_RIGHT;
        case 8: return TACTUS_KEY_MOUSE_BACK;
        case 9: return TACTUS_KEY_MOUSE_FORWARD;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

unsigned tactus_x11_keysym_to_key(unsigned long keysym) {
    switch (keysym) {
        case XK_a: case XK_A: return TACTUS_KEY_A;
        case XK_b: case XK_B: return TACTUS_KEY_B;
        case XK_c: case XK_C: return TACTUS_KEY_C;
        case XK_d: case XK_D: return TACTUS_KEY_D;
        case XK_e: case XK_E: return TACTUS_KEY_E;
        case XK_f: case XK_F: return TACTUS_KEY_F;
        case XK_g: case XK_G: return TACTUS_KEY_G;
        case XK_h: case XK_H: return TACTUS_KEY_H;
        case XK_i: case XK_I: return TACTUS_KEY_I;
        case XK_j: case XK_J: return TACTUS_KEY_J;
        case XK_k: case XK_K: return TACTUS_KEY_K;
        case XK_l: case XK_L: return TACTUS_KEY_L;
        case XK_m: case XK_M: return TACTUS_KEY_M;
        case XK_n: case XK_N: return TACTUS_KEY_N;
        case XK_o: case XK_O: return TACTUS_KEY_O;
        case XK_p: case XK_P: return TACTUS_KEY_P;
        case XK_q: case XK_Q: return TACTUS_KEY_Q;
        case XK_r: case XK_R: return TACTUS_KEY_R;
        case XK_s: case XK_S: return TACTUS_KEY_S;
        case XK_t: case XK_T: return TACTUS_KEY_T;
        case XK_u: case XK_U: return TACTUS_KEY_U;
        case XK_v: case XK_V: return TACTUS_KEY_V;
        case XK_w: case XK_W: return TACTUS_KEY_W;
        case XK_x: case XK_X: return TACTUS_KEY_X;
        case XK_y: case XK_Y: return TACTUS_KEY_Y;
        case XK_z: case XK_Z: return TACTUS_KEY_Z;

        case XK_0: return TACTUS_KEY_0;
        case XK_1: return TACTUS_KEY_1;
        case XK_2: return TACTUS_KEY_2;
        case XK_3: return TACTUS_KEY_3;
        case XK_4: return TACTUS_KEY_4;
        case XK_5: return TACTUS_KEY_5;
        case XK_6: return TACTUS_KEY_6;
        case XK_7: return TACTUS_KEY_7;
        case XK_8: return TACTUS_KEY_8;
        case XK_9: return TACTUS_KEY_9;

        case XK_F1: return TACTUS_KEY_F1;
        case XK_F2: return TACTUS_KEY_F2;
        case XK_F3: return TACTUS_KEY_F3;
        case XK_F4: return TACTUS_KEY_F4;
        case XK_F5: return TACTUS_KEY_F5;
        case XK_F6: return TACTUS_KEY_F6;
        case XK_F7: return TACTUS_KEY_F7;
        case XK_F8: return TACTUS_KEY_F8;
        case XK_F9: return TACTUS_KEY_F9;
        case XK_F10: return TACTUS_KEY_F10;
        case XK_F11: return TACTUS_KEY_F11;
        case XK_F12: return TACTUS_KEY_F12;

        case XK_Escape: return TACTUS_KEY_ESCAPE;
        case XK_Tab: return TACTUS_KEY_TAB;
        case XK_Caps_Lock: return TACTUS_KEY_CAPS_LOCK;
        case XK_BackSpace: return TACTUS_KEY_BACKSPACE;
        case XK_Return: return TACTUS_KEY_ENTER;
        case XK_space: return TACTUS_KEY_SPACE;

        case XK_Shift_L: return TACTUS_KEY_LEFT_SHIFT;
        case XK_Shift_R: return TACTUS_KEY_RIGHT_SHIFT;
        case XK_Control_L: return TACTUS_KEY_LEFT_CONTROL;
        case XK_Control_R: return TACTUS_KEY_RIGHT_CONTROL;
        case XK_Alt_L: return TACTUS_KEY_LEFT_ALT;
        case XK_Alt_R:
        case XK_ISO_Level3_Shift:
        case XK_Mode_switch:
            return TACTUS_KEY_RIGHT_ALT;
        case XK_Super_L: case XK_Meta_L: return TACTUS_KEY_LEFT_SUPER;
        case XK_Super_R: case XK_Meta_R: return TACTUS_KEY_RIGHT_SUPER;

        case XK_minus: return TACTUS_KEY_MINUS;
        case XK_equal: return TACTUS_KEY_EQUAL;
        case XK_bracketleft: return TACTUS_KEY_LEFT_BRACKET;
        case XK_bracketright: return TACTUS_KEY_RIGHT_BRACKET;
        case XK_backslash: return TACTUS_KEY_BACKSLASH;
        case XK_semicolon: return TACTUS_KEY_SEMICOLON;
        case XK_apostrophe: return TACTUS_KEY_APOSTROPHE;
        case XK_grave: return TACTUS_KEY_GRAVE;
        case XK_comma: return TACTUS_KEY_COMMA;
        case XK_period: return TACTUS_KEY_PERIOD;
        case XK_slash: return TACTUS_KEY_SLASH;

        case XK_Insert: return TACTUS_KEY_INSERT;
        case XK_Delete: return TACTUS_KEY_DELETE;
        case XK_Home: return TACTUS_KEY_HOME;
        case XK_End: return TACTUS_KEY_END;
        case XK_Prior: return TACTUS_KEY_PAGE_UP;
        case XK_Next: return TACTUS_KEY_PAGE_DOWN;
        case XK_Up: return TACTUS_KEY_UP;
        case XK_Down: return TACTUS_KEY_DOWN;
        case XK_Left: return TACTUS_KEY_LEFT;
        case XK_Right: return TACTUS_KEY_RIGHT;

        case XK_KP_0: case XK_KP_Insert: return TACTUS_KEY_KP_0;
        case XK_KP_1: case XK_KP_End: return TACTUS_KEY_KP_1;
        case XK_KP_2: case XK_KP_Down: return TACTUS_KEY_KP_2;
        case XK_KP_3: case XK_KP_Page_Down: return TACTUS_KEY_KP_3;
        case XK_KP_4: case XK_KP_Left: return TACTUS_KEY_KP_4;
        case XK_KP_5: case XK_KP_Begin: return TACTUS_KEY_KP_5;
        case XK_KP_6: case XK_KP_Right: return TACTUS_KEY_KP_6;
        case XK_KP_7: case XK_KP_Home: return TACTUS_KEY_KP_7;
        case XK_KP_8: case XK_KP_Up: return TACTUS_KEY_KP_8;
        case XK_KP_9: case XK_KP_Page_Up: return TACTUS_KEY_KP_9;
        case XK_KP_Decimal: case XK_KP_Separator: return TACTUS_KEY_KP_DECIMAL;
        case XK_KP_Divide: return TACTUS_KEY_KP_DIVIDE;
        case XK_KP_Multiply: return TACTUS_KEY_KP_MULTIPLY;
        case XK_KP_Subtract: return TACTUS_KEY_KP_SUBTRACT;
        case XK_KP_Add: return TACTUS_KEY_KP_ADD;
        case XK_KP_Enter: return TACTUS_KEY_KP_ENTER;
        case XK_Num_Lock: return TACTUS_KEY_NUM_LOCK;

        case XK_Print: return TACTUS_KEY_PRINT_SCREEN;
        case XK_Scroll_Lock: return TACTUS_KEY_SCROLL_LOCK;
        case XK_Pause: return TACTUS_KEY_PAUSE;
        case XK_Menu: return TACTUS_KEY_MENU;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

static unsigned x11_keycode_to_key(
    x11_state *st, KeyCode keycode, unsigned group) {
    const unsigned keycode_index = (unsigned)keycode;
    if (keycode_index < X11_KEY_CACHE_KEYCODES &&
        group < X11_KEY_CACHE_GROUPS) {
        unsigned char *cached = &st->key_cache[group][keycode_index];
        if (*cached != X11_KEY_CACHE_INVALID) return *cached;
        const KeySym symbol =
            XkbKeycodeToKeysym(st->dpy, keycode, (int)group, 0);
        const unsigned code =
            tactus_x11_keysym_to_key((unsigned long)symbol);
        *cached = (unsigned char)code;
        return code;
    }
    const KeySym symbol = XkbKeycodeToKeysym(st->dpy, keycode, (int)group, 0);
    return tactus_x11_keysym_to_key((unsigned long)symbol);
}

static unsigned x11_device_absolute_axes(x11_state *st, int device_id) {
    if (device_id <= 0) return 0;

    for (size_t i = 0; i < st->device_mode_count; ++i) {
        if (st->device_modes[i].valid &&
            st->device_modes[i].device_id == device_id) {
            return st->device_modes[i].absolute_axes;
        }
    }

    unsigned absolute_axes = 0;
    int device_count = 0;
    XIDeviceInfo *info = XIQueryDevice(st->dpy, device_id, &device_count);
    if (!info) return 0;

    for (int i = 0; i < device_count; ++i) {
        for (int c = 0; c < info[i].num_classes; ++c) {
            const XIAnyClassInfo *cls = info[i].classes[c];
            if (cls->type != XIValuatorClass) continue;
            const XIValuatorClassInfo *valuator =
                (const XIValuatorClassInfo *)cls;
            if ((valuator->number == 0 || valuator->number == 1) &&
                valuator->mode == XIModeAbsolute) {
                absolute_axes |= 1u << (unsigned)valuator->number;
            }
        }
    }
    XIFreeDeviceInfo(info);

    size_t slot;
    if (st->device_mode_count < X11_DEVICE_CACHE_SIZE) {
        slot = st->device_mode_count++;
    } else {
        slot = st->device_mode_next;
        st->device_mode_next = (st->device_mode_next + 1u) % X11_DEVICE_CACHE_SIZE;
    }
    st->device_modes[slot].device_id = device_id;
    st->device_modes[slot].absolute_axes = absolute_axes;
    st->device_modes[slot].valid = 1;
    return absolute_axes;
}

static void handle_xevent(tactus *core, x11_state *st, XEvent *event) {
    x11_update_keyboard_state(st, event);
    if (event->type != GenericEvent) return;
    if (event->xcookie.extension != st->xi_opcode) return;
    if (!XGetEventData(st->dpy, &event->xcookie)) return;

    const int evtype = event->xcookie.evtype;
    switch (evtype) {
        case XI_DeviceChanged:
            st->device_mode_count = 0;
            st->device_mode_next = 0;
            break;

        case XI_RawMotion: {
            const XIRawEvent *raw = (const XIRawEvent *)event->xcookie.data;
            const XIValuatorState *valuators = &raw->valuators;
            const int source = raw->sourceid > 0 ? raw->sourceid : raw->deviceid;
            const unsigned absolute_axes = x11_device_absolute_axes(st, source);

            double dx = 0.0;
            double dy = 0.0;
            int have_x = 0;
            int have_y = 0;
            int value_index = 0;

            if (valuators->mask) {
                for (int byte = 0; byte < valuators->mask_len; ++byte) {
                    const unsigned bits = valuators->mask[byte];
                    if (bits == 0) continue;
                    for (int bit = 0; bit < 8; ++bit) {
                        if ((bits & (1u << bit)) == 0) continue;
                        const int axis = byte * 8 + bit;
                        if (axis == 0 || axis == 1) {
                            if ((absolute_axes & (1u << (unsigned)axis)) == 0) {
                                double value = 0.0;
                                if (raw->raw_values) {
                                    value = raw->raw_values[value_index];
                                } else if (valuators->values) {
                                    value = valuators->values[value_index];
                                }
                                if (axis == 0) {
                                    dx = value;
                                    have_x = 1;
                                } else {
                                    dy = value;
                                    have_y = 1;
                                }
                            }
                        }
                        ++value_index;
                    }
                }
            }

            const int32_t ix = have_x ? round_to_i32(dx) : 0;
            const int32_t iy = have_y ? round_to_i32(dy) : 0;
            if (ix != 0 || iy != 0) {
                tactus_internal_submit(
                    core, tactus_now_ns(), TACTUS_EVENT_MOUSE_MOTION, 0, ix, iy);
            }
            break;
        }

        case XI_RawButtonPress:
        case XI_RawButtonRelease: {
            const XIRawEvent *raw = (const XIRawEvent *)event->xcookie.data;
            const int press = evtype == XI_RawButtonPress;
            const unsigned detail = (unsigned)raw->detail;
            int32_t vertical = 0;
            int32_t horizontal = 0;
            if (tactus_x11_button_to_wheel(detail, &vertical, &horizontal)) {
                if (press) {
                    tactus_internal_submit(
                        core, tactus_now_ns(), TACTUS_EVENT_WHEEL, 0,
                        vertical, horizontal);
                }
            } else {
                const unsigned code = tactus_x11_button_to_key(detail);
                tactus_internal_submit(
                    core, tactus_now_ns(), TACTUS_EVENT_MOUSE_BUTTON,
                    code, press ? 1 : 0, 0);
            }
            break;
        }

        case XI_RawKeyPress:
        case XI_RawKeyRelease: {
            const XIRawEvent *raw = (const XIRawEvent *)event->xcookie.data;
            const int press = evtype == XI_RawKeyPress;
            const KeyCode keycode = (KeyCode)raw->detail;
            const unsigned code =
                x11_keycode_to_key(st, keycode, st->group);
            tactus_internal_submit(
                core, tactus_now_ns(), TACTUS_EVENT_KEY, code,
                press ? 1 : 0, 0);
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
    .flags = TACTUS_CAP_MOUSE | TACTUS_CAP_KEYBOARD | TACTUS_CAP_WHEEL | TACTUS_CAP_RAW_MOTION,
    .start = x11_start,
    .stop = x11_stop,
    .wake = x11_wake,
    .flush = x11_flush,
    .wait = x11_wait,
};
