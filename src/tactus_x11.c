/* SPDX-License-Identifier: MPL-2.0 */
/* X11 backend lifecycle, event loop, and host callbacks. */
#include "tactus_x11_internal.h"


int x11_start(
    const tact_host *host, void **state, char *err, size_t err_cap) {
    tactus_backend_set_timestamp_hint(host, TACT_TIMESTAMP_RECEIPT, 0);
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
    st->host = host;
    st->dpy = dpy;
    st->xi_opcode = opcode;
    st->xi_minor = minor;
    st->touch_supported = touch_supported;
    tactus_linux_wake_pipe_init(st->wake_pipe);
    atomic_init(&st->wake_pending, 0);

    if (tactus_linux_wake_pipe_open(st->wake_pipe) != 0) {
        snprintf(err, err_cap, "X11: cannot create wake pipe");
        free(st);
        XCloseDisplay(dpy);
        return -1;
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

    if (x11_rescan(host, st, 1, 1) != 0) {
        snprintf(err, err_cap, "X11: device enumeration failed");
        while (st->device_count > 0) {
            x11_device *device = &st->devices[st->device_count - 1];
            if (device->token) tactus_backend_discard_device(host, device->token);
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
        tactus_backend_publish_device_added(host, st->devices[i].token);
    }

    *state = st;
    return 0;
}

void x11_stop(void *state) {
    x11_state *st = (x11_state *)state;
    if (!st) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        free(st->devices[i].controls);
    }
    free(st->devices);
    st->devices = NULL;
    x11_free_state(st);
}

void x11_wake(void *state) {
    x11_state *st = (x11_state *)state;
    if (!st) return;
    tactus_linux_wake_pipe_signal(st->wake_pipe, &st->wake_pending);
}

int x11_take_wake(x11_state *st) {
    return tactus_linux_wake_pipe_take(st->wake_pipe, &st->wake_pending);
}

void x11_drain_wake(x11_state *st) {
    tactus_linux_wake_pipe_reset(st->wake_pipe, &st->wake_pending);
}

void x11_flush(void *state) {
    x11_state *st = (x11_state *)state;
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
            handle_xevent(st->host, st, &event);
        }
    }
    x11_drain_wake(st);
}

void x11_wait(void *state, int timeout_ms) {
    x11_state *st = (x11_state *)state;
    if (!st) return;

    tactus_linux_poll_deadline deadline;
    tactus_linux_poll_deadline_init(&deadline, timeout_ms);
    for (;;) {
        if (tactus_backend_stopping(st->host)) return;
        if (x11_take_wake(st)) return;

        if (XPending(st->dpy) > 0) {
            while (XPending(st->dpy) > 0) {
                if (tactus_backend_stopping(st->host)) return;
                if (x11_take_wake(st)) return;
                XEvent event;
                XNextEvent(st->dpy, &event);
                handle_xevent(st->host, st, &event);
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

        const int rc = poll(
            fds, 2, tactus_linux_poll_timeout(&deadline));
        if (rc < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (rc == 0) return;
        if (fds[1].revents & POLLIN) {
            x11_drain_wake(st);
            return;
        }
        if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
        if (fds[0].revents & POLLIN) continue;
        if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
    }
}

const tact_backend_ops tactus_x11_ops = {
    .abi_version = TACT_BACKEND_ABI_VERSION,
    .name = "x11-xinput2",
    /* XI2 2.2 touch contacts and XIM/XLookupString text are implemented;
     * XI2 has no native gesture protocol here, and raw X11 input provides no
     * generic device output. */
    .flags = TACT_FEATURE_HOTPLUG | TACT_FEATURE_CONTACTS | TACT_FEATURE_TEXT |
        TACT_FEATURE_FRAME_GROUPING | TACT_FEATURE_ACTIVE_LAYOUT_TEXT,
    .start = x11_start,
    .stop = x11_stop,
    .wake = x11_wake,
    .flush = x11_flush,
    .wait = x11_wait,
};
