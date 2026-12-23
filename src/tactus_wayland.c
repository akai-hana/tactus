/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux/Wayland raw input backend.
 *
 * Wayland deliberately has no protocol for global raw device input; a client
 * only receives events while one of its own surfaces has focus. To provide the
 * same process-independent raw input model as the X11 and Windows backends,
 * this backend reads the compositor input stack through libinput (udev seat
 * discovery) and maps keyboard events with xkbcommon. Focus/capture gating and
 * synthetic releases belong to the core.
 *
 * Access to /dev/input devices is required (for example through the active
 * session's logind/uaccess ACL or the input group), just like the evdev
 * backend.
 */
#if !defined(_WIN32)
#define _GNU_SOURCE
#endif

#include "tactus_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <libinput.h>
#include <libudev.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

#include "tactus_linux_map.h"

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

typedef struct wayland_state {
    struct libinput *libinput;
    struct udev *udev;
    struct xkb_context *xkb_context;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    int wake_pipe[2];
    _Atomic int wake_pending;
} wayland_state;

static int32_t wayland_round_to_i32(double value) {
    if (value >= 2147483647.0) return 2147483647;
    if (value <= -2147483648.0) return -2147483648;
    return (int32_t)(value >= 0.0 ? value + 0.5 : value - 0.5);
}

unsigned tactus_wayland_keysym_to_key(uint32_t keysym) {
    switch (keysym) {
        case XKB_KEY_a: case XKB_KEY_A: return TACTUS_KEY_A;
        case XKB_KEY_b: case XKB_KEY_B: return TACTUS_KEY_B;
        case XKB_KEY_c: case XKB_KEY_C: return TACTUS_KEY_C;
        case XKB_KEY_d: case XKB_KEY_D: return TACTUS_KEY_D;
        case XKB_KEY_e: case XKB_KEY_E: return TACTUS_KEY_E;
        case XKB_KEY_f: case XKB_KEY_F: return TACTUS_KEY_F;
        case XKB_KEY_g: case XKB_KEY_G: return TACTUS_KEY_G;
        case XKB_KEY_h: case XKB_KEY_H: return TACTUS_KEY_H;
        case XKB_KEY_i: case XKB_KEY_I: return TACTUS_KEY_I;
        case XKB_KEY_j: case XKB_KEY_J: return TACTUS_KEY_J;
        case XKB_KEY_k: case XKB_KEY_K: return TACTUS_KEY_K;
        case XKB_KEY_l: case XKB_KEY_L: return TACTUS_KEY_L;
        case XKB_KEY_m: case XKB_KEY_M: return TACTUS_KEY_M;
        case XKB_KEY_n: case XKB_KEY_N: return TACTUS_KEY_N;
        case XKB_KEY_o: case XKB_KEY_O: return TACTUS_KEY_O;
        case XKB_KEY_p: case XKB_KEY_P: return TACTUS_KEY_P;
        case XKB_KEY_q: case XKB_KEY_Q: return TACTUS_KEY_Q;
        case XKB_KEY_r: case XKB_KEY_R: return TACTUS_KEY_R;
        case XKB_KEY_s: case XKB_KEY_S: return TACTUS_KEY_S;
        case XKB_KEY_t: case XKB_KEY_T: return TACTUS_KEY_T;
        case XKB_KEY_u: case XKB_KEY_U: return TACTUS_KEY_U;
        case XKB_KEY_v: case XKB_KEY_V: return TACTUS_KEY_V;
        case XKB_KEY_w: case XKB_KEY_W: return TACTUS_KEY_W;
        case XKB_KEY_x: case XKB_KEY_X: return TACTUS_KEY_X;
        case XKB_KEY_y: case XKB_KEY_Y: return TACTUS_KEY_Y;
        case XKB_KEY_z: case XKB_KEY_Z: return TACTUS_KEY_Z;

        case XKB_KEY_0: return TACTUS_KEY_0;
        case XKB_KEY_1: return TACTUS_KEY_1;
        case XKB_KEY_2: return TACTUS_KEY_2;
        case XKB_KEY_3: return TACTUS_KEY_3;
        case XKB_KEY_4: return TACTUS_KEY_4;
        case XKB_KEY_5: return TACTUS_KEY_5;
        case XKB_KEY_6: return TACTUS_KEY_6;
        case XKB_KEY_7: return TACTUS_KEY_7;
        case XKB_KEY_8: return TACTUS_KEY_8;
        case XKB_KEY_9: return TACTUS_KEY_9;

        case XKB_KEY_F1: return TACTUS_KEY_F1;
        case XKB_KEY_F2: return TACTUS_KEY_F2;
        case XKB_KEY_F3: return TACTUS_KEY_F3;
        case XKB_KEY_F4: return TACTUS_KEY_F4;
        case XKB_KEY_F5: return TACTUS_KEY_F5;
        case XKB_KEY_F6: return TACTUS_KEY_F6;
        case XKB_KEY_F7: return TACTUS_KEY_F7;
        case XKB_KEY_F8: return TACTUS_KEY_F8;
        case XKB_KEY_F9: return TACTUS_KEY_F9;
        case XKB_KEY_F10: return TACTUS_KEY_F10;
        case XKB_KEY_F11: return TACTUS_KEY_F11;
        case XKB_KEY_F12: return TACTUS_KEY_F12;

        case XKB_KEY_Escape: return TACTUS_KEY_ESCAPE;
        case XKB_KEY_Tab: return TACTUS_KEY_TAB;
        case XKB_KEY_Caps_Lock: return TACTUS_KEY_CAPS_LOCK;
        case XKB_KEY_BackSpace: return TACTUS_KEY_BACKSPACE;
        case XKB_KEY_Return: return TACTUS_KEY_ENTER;
        case XKB_KEY_space: return TACTUS_KEY_SPACE;

        case XKB_KEY_Shift_L: return TACTUS_KEY_LEFT_SHIFT;
        case XKB_KEY_Shift_R: return TACTUS_KEY_RIGHT_SHIFT;
        case XKB_KEY_Control_L: return TACTUS_KEY_LEFT_CONTROL;
        case XKB_KEY_Control_R: return TACTUS_KEY_RIGHT_CONTROL;
        case XKB_KEY_Alt_L: return TACTUS_KEY_LEFT_ALT;
        case XKB_KEY_Alt_R:
        case XKB_KEY_ISO_Level3_Shift:
        case XKB_KEY_Mode_switch:
            return TACTUS_KEY_RIGHT_ALT;
        case XKB_KEY_Super_L:
        case XKB_KEY_Meta_L:
            return TACTUS_KEY_LEFT_SUPER;
        case XKB_KEY_Super_R:
        case XKB_KEY_Meta_R:
            return TACTUS_KEY_RIGHT_SUPER;

        case XKB_KEY_minus: return TACTUS_KEY_MINUS;
        case XKB_KEY_equal: return TACTUS_KEY_EQUAL;
        case XKB_KEY_bracketleft: return TACTUS_KEY_LEFT_BRACKET;
        case XKB_KEY_bracketright: return TACTUS_KEY_RIGHT_BRACKET;
        case XKB_KEY_backslash: return TACTUS_KEY_BACKSLASH;
        case XKB_KEY_semicolon: return TACTUS_KEY_SEMICOLON;
        case XKB_KEY_apostrophe: return TACTUS_KEY_APOSTROPHE;
        case XKB_KEY_grave: return TACTUS_KEY_GRAVE;
        case XKB_KEY_comma: return TACTUS_KEY_COMMA;
        case XKB_KEY_period: return TACTUS_KEY_PERIOD;
        case XKB_KEY_slash: return TACTUS_KEY_SLASH;

        case XKB_KEY_Insert: return TACTUS_KEY_INSERT;
        case XKB_KEY_Delete: return TACTUS_KEY_DELETE;
        case XKB_KEY_Home: return TACTUS_KEY_HOME;
        case XKB_KEY_End: return TACTUS_KEY_END;
        case XKB_KEY_Prior: return TACTUS_KEY_PAGE_UP;
        case XKB_KEY_Next: return TACTUS_KEY_PAGE_DOWN;
        case XKB_KEY_Up: return TACTUS_KEY_UP;
        case XKB_KEY_Down: return TACTUS_KEY_DOWN;
        case XKB_KEY_Left: return TACTUS_KEY_LEFT;
        case XKB_KEY_Right: return TACTUS_KEY_RIGHT;

        case XKB_KEY_KP_0: case XKB_KEY_KP_Insert: return TACTUS_KEY_KP_0;
        case XKB_KEY_KP_1: case XKB_KEY_KP_End: return TACTUS_KEY_KP_1;
        case XKB_KEY_KP_2: case XKB_KEY_KP_Down: return TACTUS_KEY_KP_2;
        case XKB_KEY_KP_3: case XKB_KEY_KP_Page_Down: return TACTUS_KEY_KP_3;
        case XKB_KEY_KP_4: case XKB_KEY_KP_Left: return TACTUS_KEY_KP_4;
        case XKB_KEY_KP_5: case XKB_KEY_KP_Begin: return TACTUS_KEY_KP_5;
        case XKB_KEY_KP_6: case XKB_KEY_KP_Right: return TACTUS_KEY_KP_6;
        case XKB_KEY_KP_7: case XKB_KEY_KP_Home: return TACTUS_KEY_KP_7;
        case XKB_KEY_KP_8: case XKB_KEY_KP_Up: return TACTUS_KEY_KP_8;
        case XKB_KEY_KP_9: case XKB_KEY_KP_Page_Up: return TACTUS_KEY_KP_9;
        case XKB_KEY_KP_Decimal:
        case XKB_KEY_KP_Separator:
            return TACTUS_KEY_KP_DECIMAL;
        case XKB_KEY_KP_Divide: return TACTUS_KEY_KP_DIVIDE;
        case XKB_KEY_KP_Multiply: return TACTUS_KEY_KP_MULTIPLY;
        case XKB_KEY_KP_Subtract: return TACTUS_KEY_KP_SUBTRACT;
        case XKB_KEY_KP_Add: return TACTUS_KEY_KP_ADD;
        case XKB_KEY_KP_Enter: return TACTUS_KEY_KP_ENTER;
        case XKB_KEY_Num_Lock: return TACTUS_KEY_NUM_LOCK;

        case XKB_KEY_Print: return TACTUS_KEY_PRINT_SCREEN;
        case XKB_KEY_Scroll_Lock: return TACTUS_KEY_SCROLL_LOCK;
        case XKB_KEY_Pause: return TACTUS_KEY_PAUSE;
        case XKB_KEY_Menu: return TACTUS_KEY_MENU;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

static unsigned wayland_keycode_to_key(wayland_state *st, uint32_t keycode) {
    if (!st->xkb_state || !st->xkb_keymap) {
        return tactus_linux_keycode_to_key(keycode);
    }
    const xkb_keycode_t xkb_key = (xkb_keycode_t)keycode + 8u;
    xkb_layout_index_t layout =
        xkb_state_key_get_layout(st->xkb_state, xkb_key);
    if (layout == XKB_LAYOUT_INVALID) layout = 0;
    const xkb_keysym_t *syms = NULL;
    const int count = xkb_keymap_key_get_syms_by_level(
        st->xkb_keymap, xkb_key, layout, 0, &syms);
    if (count <= 0 || !syms) return TACTUS_KEY_UNKNOWN;
    return tactus_wayland_keysym_to_key((uint32_t)syms[0]);
}

static void wayland_update_xkb_key(
    wayland_state *st, uint32_t keycode, int pressed) {
    if (!st->xkb_state) return;
    (void)xkb_state_update_key(
        st->xkb_state, (xkb_keycode_t)keycode + 8u,
        pressed ? XKB_KEY_DOWN : XKB_KEY_UP);
}

static void wayland_update_xkb_state(
    wayland_state *st, struct libinput_event *event) {
    if (!st->xkb_state ||
        libinput_event_get_type(event) != LIBINPUT_EVENT_KEYBOARD_KEY) {
        return;
    }
    struct libinput_event_keyboard *ke =
        libinput_event_get_keyboard_event(event);
    if (!ke) return;
    wayland_update_xkb_key(
        st,
        libinput_event_keyboard_get_key(ke),
        libinput_event_keyboard_get_key_state(ke) ==
            LIBINPUT_KEY_STATE_PRESSED);
}

static void wayland_handle_event(
    tactus *core, wayland_state *st, struct libinput_event *event) {
    const enum libinput_event_type type = libinput_event_get_type(event);
    switch (type) {
        case LIBINPUT_EVENT_KEYBOARD_KEY: {
            struct libinput_event_keyboard *ke =
                libinput_event_get_keyboard_event(event);
            if (!ke) break;
            const uint32_t keycode = libinput_event_keyboard_get_key(ke);
            const int pressed =
                libinput_event_keyboard_get_key_state(ke) ==
                LIBINPUT_KEY_STATE_PRESSED;
            const unsigned code = wayland_keycode_to_key(st, keycode);
            wayland_update_xkb_key(st, keycode, pressed);
            tactus_internal_submit(
                core, 0, TACTUS_EVENT_KEY, code, pressed ? 1 : 0, 0);
            break;
        }

        case LIBINPUT_EVENT_POINTER_MOTION: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const double dx = libinput_event_pointer_get_dx_unaccelerated(pe);
            const double dy = libinput_event_pointer_get_dy_unaccelerated(pe);
            const int32_t ix = wayland_round_to_i32(dx);
            const int32_t iy = wayland_round_to_i32(dy);
            if (ix != 0 || iy != 0) {
                tactus_internal_submit(
                    core, 0, TACTUS_EVENT_MOUSE_MOTION, 0, ix, iy);
            }
            break;
        }

        case LIBINPUT_EVENT_POINTER_BUTTON: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const unsigned button =
                (unsigned)libinput_event_pointer_get_button(pe);
            const int pressed =
                libinput_event_pointer_get_button_state(pe) ==
                LIBINPUT_BUTTON_STATE_PRESSED;
            tactus_internal_submit(
                core, 0, TACTUS_EVENT_MOUSE_BUTTON,
                tactus_linux_button_to_key(button), pressed ? 1 : 0, 0);
            break;
        }

        case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const double vertical_v120 =
                libinput_event_pointer_get_scroll_value_v120(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL);
            const double horizontal_v120 =
                libinput_event_pointer_get_scroll_value_v120(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL);
            /* libinput reports positive vertical as down/away from user;
             * Tactus reports positive vertical as up. Horizontal is right. */
            const int32_t vertical = -wayland_round_to_i32(vertical_v120);
            const int32_t horizontal =
                wayland_round_to_i32(horizontal_v120);
            if (vertical != 0 || horizontal != 0) {
                tactus_internal_submit(
                    core, 0, TACTUS_EVENT_WHEEL, 0, vertical, horizontal);
            }
            break;
        }

        default:
            break;
    }
}

static int wayland_open_restricted(
    const char *path, int flags, void *user_data) {
    (void)user_data;
    const int fd = open(path, flags | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -errno;
    return fd;
}

static void wayland_close_restricted(int fd, void *user_data) {
    (void)user_data;
    if (fd >= 0) close(fd);
}

static const struct libinput_interface wayland_libinput_interface = {
    .open_restricted = wayland_open_restricted,
    .close_restricted = wayland_close_restricted,
};

static void wayland_drain_pipe(wayland_state *st) {
    unsigned char buf[64];
    while (read(st->wake_pipe[0], buf, sizeof(buf)) > 0) {}
}

static void wayland_drain_wake(wayland_state *st) {
    (void)atomic_exchange_explicit(&st->wake_pending, 0, memory_order_acq_rel);
    wayland_drain_pipe(st);
}

static int wayland_take_wake(wayland_state *st) {
    if (!atomic_load_explicit(&st->wake_pending, memory_order_acquire)) {
        return 0;
    }
    if (!atomic_exchange_explicit(&st->wake_pending, 0, memory_order_acq_rel)) {
        return 0;
    }
    wayland_drain_pipe(st);
    return 1;
}

static void wayland_destroy_state(wayland_state *st) {
    if (st->xkb_state) xkb_state_unref(st->xkb_state);
    if (st->xkb_keymap) xkb_keymap_unref(st->xkb_keymap);
    if (st->xkb_context) xkb_context_unref(st->xkb_context);
    if (st->libinput) libinput_unref(st->libinput);
    if (st->udev) udev_unref(st->udev);
    if (st->wake_pipe[0] >= 0) close(st->wake_pipe[0]);
    if (st->wake_pipe[1] >= 0) close(st->wake_pipe[1]);
    free(st);
}

static int wayland_start(tactus *core, char *err, size_t err_cap) {
    wayland_state *st = (wayland_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "Wayland: state allocation failed");
        return -1;
    }
    st->wake_pipe[0] = -1;
    st->wake_pipe[1] = -1;
    atomic_init(&st->wake_pending, 0);

    st->udev = udev_new();
    if (!st->udev) {
        snprintf(err, err_cap, "Wayland: cannot create udev context");
        wayland_destroy_state(st);
        return -1;
    }
    st->libinput = libinput_udev_create_context(
        &wayland_libinput_interface, st, st->udev);
    if (!st->libinput) {
        snprintf(err, err_cap, "Wayland: cannot create libinput context");
        wayland_destroy_state(st);
        return -1;
    }
    libinput_log_set_priority(st->libinput, LIBINPUT_LOG_PRIORITY_ERROR);
    const char *seat = getenv("XDG_SEAT");
    if (!seat || seat[0] == '\0') seat = "seat0";
    if (libinput_udev_assign_seat(st->libinput, seat) != 0) {
        snprintf(err, err_cap, "Wayland: cannot assign libinput seat %s", seat);
        wayland_destroy_state(st);
        return -1;
    }

    /* assign_seat() succeeds even when every device fails to open (for
     * example due to /dev/input permissions). Dispatch once and verify that
     * libinput actually accepted at least one device before reporting ready. */
    if (libinput_dispatch(st->libinput) < 0) {
        snprintf(err, err_cap, "Wayland: libinput dispatch failed");
        wayland_destroy_state(st);
        return -1;
    }
    int device_count = 0;
    struct libinput_event *initial_event;
    while ((initial_event = libinput_get_event(st->libinput)) != NULL) {
        if (libinput_event_get_type(initial_event) ==
            LIBINPUT_EVENT_DEVICE_ADDED) {
            ++device_count;
        }
        libinput_event_destroy(initial_event);
    }
    if (device_count == 0) {
        snprintf(
            err, err_cap,
            "Wayland: no readable input devices on seat %s "
            "(check /dev/input permissions)",
            seat);
        wayland_destroy_state(st);
        return -1;
    }

    st->xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (st->xkb_context) {
        st->xkb_keymap = xkb_keymap_new_from_names(
            st->xkb_context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (st->xkb_keymap) {
            st->xkb_state = xkb_state_new(st->xkb_keymap);
        }
    }

    if (pipe(st->wake_pipe) != 0) {
        snprintf(err, err_cap, "Wayland: cannot create wake pipe");
        wayland_destroy_state(st);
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

    core->backend = st;
    return 0;
}

static void wayland_stop(tactus *core) {
    wayland_state *st = (wayland_state *)core->backend;
    if (!st) return;
    wayland_destroy_state(st);
    core->backend = NULL;
}

static void wayland_wake(tactus *core) {
    wayland_state *st = (wayland_state *)core->backend;
    if (!st || st->wake_pipe[1] < 0) return;
    if (atomic_exchange_explicit(&st->wake_pending, 1, memory_order_acq_rel) != 0) {
        return;
    }
    const unsigned char byte = 1;
    while (write(st->wake_pipe[1], &byte, 1) < 0 && errno == EINTR) {}
}

static void wayland_flush(tactus *core) {
    wayland_state *st = (wayland_state *)core->backend;
    if (!st || !st->libinput) return;
    if (libinput_dispatch(st->libinput) >= 0) {
        struct libinput_event *event;
        while ((event = libinput_get_event(st->libinput)) != NULL) {
            /* Keep keyboard modifier/layout state current even though the
             * stale raw events themselves are discarded. */
            wayland_update_xkb_state(st, event);
            libinput_event_destroy(event);
        }
    }
    wayland_drain_wake(st);
}

static void wayland_wait(tactus *core) {
    wayland_state *st = (wayland_state *)core->backend;
    if (!st || !st->libinput) return;

    for (;;) {
        if (tactus_internal_stopping(core)) return;
        if (wayland_take_wake(st)) return;

        const int fd = libinput_get_fd(st->libinput);
        struct pollfd fds[2] = {
            { .fd = fd, .events = POLLIN, .revents = 0 },
            { .fd = st->wake_pipe[0], .events = POLLIN, .revents = 0 },
        };
        const int rc = poll(fds, 2, -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (fds[1].revents & POLLIN) {
            wayland_drain_wake(st);
            return;
        }
        if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
        if (fds[0].revents & POLLIN) {
            if (libinput_dispatch(st->libinput) < 0) return;
            struct libinput_event *event;
            while ((event = libinput_get_event(st->libinput)) != NULL) {
                if (tactus_internal_stopping(core) ||
                    atomic_load_explicit(
                        &st->wake_pending, memory_order_acquire)) {
                    libinput_event_destroy(event);
                    break;
                }
                wayland_handle_event(core, st, event);
                libinput_event_destroy(event);
            }
            return;
        }
        if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
    }
}

const tactus_backend_ops tactus_wayland_ops = {
    .name = "wayland-libinput",
    .flags = TACTUS_CAP_MOUSE | TACTUS_CAP_KEYBOARD |
             TACTUS_CAP_WHEEL | TACTUS_CAP_RAW_MOTION,
    .start = wayland_start,
    .stop = wayland_stop,
    .wake = wayland_wake,
    .flush = wayland_flush,
    .wait = wayland_wait,
};
