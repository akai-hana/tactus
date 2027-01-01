/* SPDX-License-Identifier: MPL-2.0 */
/* Wayland backend lifecycle, event loop, and host callbacks. */
#include "tactus_wayland_internal.h"


int wayland_open_restricted(
    const char *path, int flags, void *user_data) {
    (void)user_data;
    const int fd = open(path, flags | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -errno;
    return fd;
}

void wayland_close_restricted(int fd, void *user_data) {
    (void)user_data;
    if (fd >= 0) close(fd);
}

static const struct libinput_interface wayland_libinput_interface = {
    .open_restricted = wayland_open_restricted,
    .close_restricted = wayland_close_restricted,
};

void wayland_drain_wake(wayland_state *st) {
    tactus_linux_wake_pipe_reset(st->wake_pipe, &st->wake_pending);
}

int wayland_take_wake(wayland_state *st) {
    return tactus_linux_wake_pipe_take(st->wake_pipe, &st->wake_pending);
}

void wayland_destroy_state(wayland_state *st) {
    if (!st) return;
    wayland_free_devices(st);
    if (st->libinput) libinput_unref(st->libinput);
    if (st->udev) udev_unref(st->udev);
    tactus_linux_wake_pipe_close(st->wake_pipe);
    free(st);
}

int wayland_start(
    const tact_host *host, void **state, char *err, size_t err_cap) {
    tactus_backend_set_timestamp_hint(host, TACT_TIMESTAMP_KERNEL, 1000);
    wayland_state *st = (wayland_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "Wayland: state allocation failed");
        return -1;
    }
    st->host = host;
    tactus_linux_wake_pipe_init(st->wake_pipe);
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
    if (tactus_linux_wake_pipe_open(st->wake_pipe) != 0) {
        snprintf(err, err_cap, "Wayland: cannot create wake pipe");
        wayland_destroy_state(st);
        return -1;
    }

    /* assign_seat() succeeds even when every device fails to open (for
     * example due to /dev/input permissions). Dispatch once and register the
     * accepted devices before reporting ready. */
    if (libinput_dispatch(st->libinput) < 0) {
        snprintf(err, err_cap, "Wayland: libinput dispatch failed");
        wayland_destroy_state(st);
        return -1;
    }
    struct libinput_event *initial_event;
    while ((initial_event = libinput_get_event(st->libinput)) != NULL) {
        wayland_handle_event(host, st, initial_event);
        libinput_event_destroy(initial_event);
    }
    if (st->device_count == 0) {
        snprintf(
            err, err_cap,
            "Wayland: no readable pointer/keyboard devices on seat %s "
            "(check /dev/input permissions)",
            seat);
        wayland_destroy_state(st);
        return -1;
    }
    *state = st;
    return 0;
}

void wayland_stop(void *state) {
    wayland_state *st = (wayland_state *)state;
    if (!st) return;
    wayland_destroy_state(st);
}

void wayland_wake(void *state) {
    wayland_state *st = (wayland_state *)state;
    if (!st) return;
    tactus_linux_wake_pipe_signal(st->wake_pipe, &st->wake_pending);
}

void wayland_flush(void *state) {
    wayland_state *st = (wayland_state *)state;
    if (!st || !st->libinput) return;
    if (libinput_dispatch(st->libinput) >= 0) {
        struct libinput_event *event;
        while ((event = libinput_get_event(st->libinput)) != NULL) {
            const enum libinput_event_type type =
                libinput_event_get_type(event);
            if (type == LIBINPUT_EVENT_DEVICE_ADDED ||
                type == LIBINPUT_EVENT_DEVICE_REMOVED ||
                type == LIBINPUT_EVENT_SWITCH_TOGGLE) {
                wayland_handle_event(st->host, st, event);
            }
            libinput_event_destroy(event);
        }
    }
    wayland_drain_wake(st);
}

void wayland_wait(void *state, int timeout_ms) {
    wayland_state *st = (wayland_state *)state;
    if (!st || !st->libinput) return;

    tactus_linux_poll_deadline deadline;
    tactus_linux_poll_deadline_init(&deadline, timeout_ms);
    for (;;) {
        if (tactus_backend_stopping(st->host)) return;
        if (wayland_take_wake(st)) return;

        const int fd = libinput_get_fd(st->libinput);
        struct pollfd fds[2] = {
            { .fd = fd, .events = POLLIN, .revents = 0 },
            { .fd = st->wake_pipe[0], .events = POLLIN, .revents = 0 },
        };
        const int rc = poll(
            fds, 2, tactus_linux_poll_timeout(&deadline));
        if (rc < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (rc == 0) return;
        if (fds[1].revents & POLLIN) {
            wayland_drain_wake(st);
            return;
        }
        if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
        if (fds[0].revents & POLLIN) {
            if (libinput_dispatch(st->libinput) < 0) return;
            struct libinput_event *event;
            int discard = 0;
            while ((event = libinput_get_event(st->libinput)) != NULL) {
                if (!discard &&
                    (tactus_backend_stopping(st->host) ||
                     atomic_load_explicit(
                         &st->wake_pending, memory_order_acquire))) {
                    discard = 1;
                }
                if (!discard) wayland_handle_event(st->host, st, event);
                libinput_event_destroy(event);
            }
            return;
        }
        if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
    }
}

wayland_device *wayland_find_by_device_id(
    wayland_state *st, uint32_t device_id) {
    if (!st || device_id == 0) return NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        wayland_device *dev = &st->devices[i];
        if (dev->token && tactus_backend_device_id(st->host, dev->token) == device_id) {
            return dev;
        }
    }
    return NULL;
}

int wayland_output_scalar(
    void *state, uint32_t device_id, uint32_t output_id, int32_t value) {
    wayland_state *st = (wayland_state *)state;
    wayland_device *dev = wayland_find_by_device_id(st, device_id);
    if (!dev || output_id == 0 || output_id > dev->output_count) return -1;
    const wayland_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACT_OUTPUT_KIND_LED) return -1;
    return tactus_linux_output_led(
        dev->evdev_fd, dev->evdev_writable,
        output->native_type, output->native_code, value);
}

int wayland_rumble(
    void *state, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms) {
    wayland_state *st = (wayland_state *)state;
    wayland_device *dev = wayland_find_by_device_id(st, device_id);
    if (!dev || dev->evdev_fd < 0 || !dev->evdev_writable) return -1;
    int have_rumble = 0;
    for (size_t i = 0; i < dev->output_count; ++i) {
        if (dev->outputs[i].kind == TACT_OUTPUT_KIND_RUMBLE &&
            dev->outputs[i].native_type == EV_FF) {
            have_rumble = 1;
            break;
        }
    }
    if (!have_rumble) return -1;
    return tactus_linux_rumble_apply(
        dev->evdev_fd, dev->evdev_writable,
        &dev->ff_uploaded, &dev->ff_effect_id,
        low, high, duration_ms);
}

const tact_backend_ops tactus_wayland_ops = {
    .abi_version = TACT_BACKEND_ABI_VERSION,
    .name = "wayland-libinput",
    .flags = TACT_FEATURE_HOTPLUG | TACT_FEATURE_CONTACTS |
        TACT_FEATURE_GESTURES | TACT_FEATURE_OUTPUT |
        TACT_FEATURE_FRAME_GROUPING | TACT_FEATURE_OUTPUT_LED |
        TACT_FEATURE_OUTPUT_RUMBLE,
    .start = wayland_start,
    .stop = wayland_stop,
    .wake = wayland_wake,
    .flush = wayland_flush,
    .wait = wayland_wait,
    .output_scalar = wayland_output_scalar,
    .rumble = wayland_rumble,
};
