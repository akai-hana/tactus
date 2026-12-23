/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux evdev raw input backend.
 *
 * Runs on the input thread: opens readable /dev/input/event* keyboard and
 * pointer devices, watches /dev/input for hotplug via inotify, and blocks in
 * poll() on the device descriptors, inotify, and a wake pipe. It never grabs
 * devices, so the desktop and other applications keep receiving input too.
 * Focus/capture gating and synthetic releases belong to the core.
 */
#if !defined(_WIN32)
#define _GNU_SOURCE
#endif

#include "tactus_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "tactus_linux_map.h"

#include <linux/input.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

#define EVDEV_MAX_DEVICES 64u
#define EVDEV_INPUT_DIR "/dev/input"
#define EVDEV_PATH_CAPACITY 128u

typedef struct evdev_device {
    int fd;
    char path[EVDEV_PATH_CAPACITY];
    int is_keyboard;
    int is_mouse;
    int wheel_hi_res;
    int hwheel_hi_res;

    /* Accumulated per SYN_REPORT frame. */
    int32_t dx;
    int32_t dy;
    int32_t wheel;
    int32_t hwheel;
} evdev_device;

typedef struct evdev_state {
    evdev_device devices[EVDEV_MAX_DEVICES];
    size_t device_count;
    int wake_pipe[2];
    int inotify_fd;
    _Atomic int wake_pending;
} evdev_state;

static int evdev_bit_set(const uint8_t *bits, size_t bits_len, unsigned bit) {
    const size_t byte = bit / 8u;
    if (byte >= bits_len) return 0;
    return (bits[byte] >> (bit % 8u)) & 1u;
}

unsigned tactus_evdev_button_to_key(unsigned button) {
    return tactus_linux_button_to_key(button);
}

unsigned tactus_evdev_keycode_to_key(unsigned code) {
    return tactus_linux_keycode_to_key(code);
}

static void evdev_clear_frame(evdev_device *dev) {
    dev->dx = 0;
    dev->dy = 0;
    dev->wheel = 0;
    dev->hwheel = 0;
}

static void evdev_submit_frame(tactus *core, evdev_device *dev) {
    if (dev->dx != 0 || dev->dy != 0) {
        tactus_internal_submit(
            core, 0, TACTUS_EVENT_MOUSE_MOTION, 0, dev->dx, dev->dy);
    }
    if (dev->wheel != 0 || dev->hwheel != 0) {
        tactus_internal_submit(
            core, 0, TACTUS_EVENT_WHEEL, 0, dev->wheel, dev->hwheel);
    }
    evdev_clear_frame(dev);
}

static void evdev_handle_event(
    tactus *core, evdev_device *dev, const struct input_event *event) {
    switch (event->type) {
        case EV_SYN:
            if (event->code == SYN_DROPPED) {
                /* Events were lost; discard any partial frame. */
                evdev_clear_frame(dev);
            } else if (event->code == SYN_REPORT) {
                evdev_submit_frame(core, dev);
            }
            break;

        case EV_REL:
            switch (event->code) {
                case REL_X: dev->dx += event->value; break;
                case REL_Y: dev->dy += event->value; break;
                case REL_WHEEL:
                    if (!dev->wheel_hi_res) dev->wheel += event->value * 120;
                    break;
#ifdef REL_WHEEL_HI_RES
                case REL_WHEEL_HI_RES:
                    dev->wheel += event->value;
                    break;
#endif
                case REL_HWHEEL:
                    if (!dev->hwheel_hi_res) dev->hwheel += event->value * 120;
                    break;
#ifdef REL_HWHEEL_HI_RES
                case REL_HWHEEL_HI_RES:
                    dev->hwheel += event->value;
                    break;
#endif
                default:
                    break;
            }
            break;

        case EV_KEY: {
            const unsigned code = (unsigned)event->code;
            const int press = event->value != 0;
            if (code >= BTN_LEFT && code <= BTN_TASK) {
                tactus_internal_submit(
                    core, 0, TACTUS_EVENT_MOUSE_BUTTON,
                    tactus_evdev_button_to_key(code), press ? 1 : 0, 0);
                break;
            }
            tactus_internal_submit(
                core, 0, TACTUS_EVENT_KEY,
                tactus_evdev_keycode_to_key(code), press ? 1 : 0, 0);
            break;
        }

        default:
            break;
    }
}

static int evdev_open_device(const char *path, evdev_device *out) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;

    uint8_t key_bits[(KEY_MAX / 8u) + 1u];
    uint8_t rel_bits[(REL_MAX / 8u) + 1u];
    memset(key_bits, 0, sizeof(key_bits));
    memset(rel_bits, 0, sizeof(rel_bits));

    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0 ||
        ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel_bits)), rel_bits) < 0) {
        close(fd);
        return -1;
    }

    const int is_keyboard =
        evdev_bit_set(key_bits, sizeof(key_bits), KEY_A) ||
        evdev_bit_set(key_bits, sizeof(key_bits), KEY_Z) ||
        evdev_bit_set(key_bits, sizeof(key_bits), KEY_ENTER) ||
        evdev_bit_set(key_bits, sizeof(key_bits), KEY_SPACE) ||
        evdev_bit_set(key_bits, sizeof(key_bits), KEY_ESC);
    const int is_mouse =
        (evdev_bit_set(rel_bits, sizeof(rel_bits), REL_X) &&
         evdev_bit_set(rel_bits, sizeof(rel_bits), REL_Y)) ||
        evdev_bit_set(rel_bits, sizeof(rel_bits), REL_WHEEL) ||
        evdev_bit_set(key_bits, sizeof(key_bits), BTN_LEFT) ||
        evdev_bit_set(key_bits, sizeof(key_bits), BTN_RIGHT) ||
        evdev_bit_set(key_bits, sizeof(key_bits), BTN_MIDDLE);

    if (!is_keyboard && !is_mouse) {
        close(fd);
        return -1;
    }

    memset(out, 0, sizeof(*out));
    out->fd = fd;
    snprintf(out->path, sizeof(out->path), "%s", path);
    out->is_keyboard = is_keyboard;
    out->is_mouse = is_mouse;
#ifdef REL_WHEEL_HI_RES
    out->wheel_hi_res =
        evdev_bit_set(rel_bits, sizeof(rel_bits), REL_WHEEL_HI_RES);
#endif
#ifdef REL_HWHEEL_HI_RES
    out->hwheel_hi_res =
        evdev_bit_set(rel_bits, sizeof(rel_bits), REL_HWHEEL_HI_RES);
#endif
    return 0;
}

static int evdev_has_path(const evdev_state *st, const char *path) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (strcmp(st->devices[i].path, path) == 0) return 1;
    }
    return 0;
}

static void evdev_remove_at(evdev_state *st, size_t index) {
    if (index >= st->device_count) return;
    if (st->devices[index].fd >= 0) close(st->devices[index].fd);
    st->device_count--;
    if (index != st->device_count) {
        st->devices[index] = st->devices[st->device_count];
    }
    memset(&st->devices[st->device_count], 0, sizeof(st->devices[0]));
    st->devices[st->device_count].fd = -1;
}

static void evdev_remove_missing(evdev_state *st) {
    for (size_t i = 0; i < st->device_count;) {
        if (access(st->devices[i].path, F_OK) != 0) {
            evdev_remove_at(st, i);
        } else {
            ++i;
        }
    }
}

static void evdev_rescan(evdev_state *st) {
    evdev_remove_missing(st);

    DIR *dir = opendir(EVDEV_INPUT_DIR);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        char path[EVDEV_PATH_CAPACITY];
        const int n = snprintf(
            path, sizeof(path), "%s/%s", EVDEV_INPUT_DIR, entry->d_name);
        if (n <= 0 || (size_t)n >= sizeof(path)) continue;
        if (evdev_has_path(st, path)) continue;
        if (st->device_count >= EVDEV_MAX_DEVICES) break;

        evdev_device dev;
        if (evdev_open_device(path, &dev) != 0) continue;
        st->devices[st->device_count++] = dev;
    }
    closedir(dir);
}

static void evdev_drain_pipe(evdev_state *st) {
    unsigned char buf[64];
    while (read(st->wake_pipe[0], buf, sizeof(buf)) > 0) {}
}

static void evdev_drain_wake(evdev_state *st) {
    (void)atomic_exchange_explicit(&st->wake_pending, 0, memory_order_acq_rel);
    evdev_drain_pipe(st);
}

static int evdev_take_wake(evdev_state *st) {
    if (!atomic_load_explicit(&st->wake_pending, memory_order_acquire)) {
        return 0;
    }
    if (!atomic_exchange_explicit(&st->wake_pending, 0, memory_order_acq_rel)) {
        return 0;
    }
    evdev_drain_pipe(st);
    return 1;
}

static void evdev_drain_inotify(evdev_state *st) {
    if (st->inotify_fd < 0) return;
    char buf[4096];
    while (read(st->inotify_fd, buf, sizeof(buf)) > 0) {}
}

static int evdev_start(tactus *core, char *err, size_t err_cap) {
    evdev_state *st = (evdev_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "evdev: state allocation failed");
        return -1;
    }
    st->wake_pipe[0] = -1;
    st->wake_pipe[1] = -1;
    st->inotify_fd = -1;
    for (size_t i = 0; i < EVDEV_MAX_DEVICES; ++i) st->devices[i].fd = -1;
    atomic_init(&st->wake_pending, 0);

    evdev_rescan(st);
    if (st->device_count == 0) {
        snprintf(
            err, err_cap,
            "evdev: no readable keyboard/mouse devices in %s "
            "(check /dev/input permissions)",
            EVDEV_INPUT_DIR);
        free(st);
        return -1;
    }

    if (pipe(st->wake_pipe) != 0) {
        snprintf(err, err_cap, "evdev: cannot create wake pipe");
        for (size_t i = 0; i < st->device_count; ++i) {
            if (st->devices[i].fd >= 0) close(st->devices[i].fd);
        }
        free(st);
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

    st->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (st->inotify_fd >= 0) {
        (void)inotify_add_watch(
            st->inotify_fd, EVDEV_INPUT_DIR,
            IN_CREATE | IN_ATTRIB | IN_DELETE | IN_MOVED_TO | IN_MOVED_FROM);
    }

    core->backend = st;
    return 0;
}

static void evdev_stop(tactus *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i].fd >= 0) close(st->devices[i].fd);
    }
    if (st->inotify_fd >= 0) close(st->inotify_fd);
    if (st->wake_pipe[0] >= 0) close(st->wake_pipe[0]);
    if (st->wake_pipe[1] >= 0) close(st->wake_pipe[1]);
    free(st);
    core->backend = NULL;
}

static void evdev_wake(tactus *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st || st->wake_pipe[1] < 0) return;
    if (atomic_exchange_explicit(&st->wake_pending, 1, memory_order_acq_rel) != 0) {
        return;
    }
    const unsigned char byte = 1;
    while (write(st->wake_pipe[1], &byte, 1) < 0 && errno == EINTR) {}
}

static void evdev_flush(tactus *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st) return;

    for (size_t i = 0; i < st->device_count; ++i) {
        evdev_device *dev = &st->devices[i];
        if (dev->fd < 0) continue;
        struct input_event events[64];
        for (;;) {
            const ssize_t n = read(dev->fd, events, sizeof(events));
            if (n <= 0) break;
        }
        evdev_clear_frame(dev);
    }
    evdev_drain_inotify(st);
    evdev_rescan(st);
    evdev_drain_wake(st);
}

static int evdev_read_device(tactus *core, evdev_device *dev) {
    struct input_event events[64];
    for (;;) {
        const ssize_t n = read(dev->fd, events, sizeof(events));
        if (n > 0) {
            const size_t count = (size_t)n / sizeof(events[0]);
            for (size_t i = 0; i < count; ++i) {
                evdev_handle_event(core, dev, &events[i]);
            }
            continue;
        }
        if (n == 0) return -1;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        return -1;
    }
}

static void evdev_wait(tactus *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st) return;

    for (;;) {
        if (tactus_internal_stopping(core)) return;
        if (evdev_take_wake(st)) return;

        struct pollfd fds[2 + EVDEV_MAX_DEVICES];
        nfds_t nfds = 0;
        fds[nfds] = (struct pollfd){
            .fd = st->wake_pipe[0], .events = POLLIN, .revents = 0};
        nfds++;
        int inotify_index = -1;
        if (st->inotify_fd >= 0) {
            inotify_index = (int)nfds;
            fds[nfds++] = (struct pollfd){
                .fd = st->inotify_fd, .events = POLLIN, .revents = 0};
        }
        const nfds_t device_first = nfds;
        for (size_t i = 0; i < st->device_count; ++i) {
            if (st->devices[i].fd < 0) continue;
            fds[nfds++] = (struct pollfd){
                .fd = st->devices[i].fd, .events = POLLIN, .revents = 0};
        }

        const int rc = poll(fds, nfds, -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (fds[0].revents & POLLIN) {
            evdev_drain_wake(st);
            return;
        }
        if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) return;

        if (inotify_index >= 0 &&
            (fds[inotify_index].revents & POLLIN) != 0) {
            evdev_drain_inotify(st);
            evdev_rescan(st);
            return;
        }

        int processed = 0;
        size_t polled_index = device_first;
        for (size_t i = 0; i < st->device_count && polled_index < nfds; ++i) {
            evdev_device *dev = &st->devices[i];
            if (dev->fd < 0) continue;
            const short revents = fds[polled_index++].revents;
            if (revents == 0) continue;
            processed = 1;
            if (revents & POLLIN) {
                if (evdev_read_device(core, dev) != 0 && dev->fd >= 0) {
                    close(dev->fd);
                    dev->fd = -1;
                }
            }
            if (dev->fd >= 0 &&
                (revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                close(dev->fd);
                dev->fd = -1;
            }
            if (dev->fd < 0) {
                /* Mark for removal; fd already closed above. */
                dev->path[0] = '\0';
            }
        }

        /* Compact removed devices (path cleared above). */
        int removed = 0;
        for (size_t i = 0; i < st->device_count;) {
            if (st->devices[i].path[0] == '\0') {
                removed = 1;
                if (st->devices[i].fd >= 0) close(st->devices[i].fd);
                st->device_count--;
                if (i != st->device_count) {
                    st->devices[i] = st->devices[st->device_count];
                }
                memset(
                    &st->devices[st->device_count], 0,
                    sizeof(st->devices[0]));
                st->devices[st->device_count].fd = -1;
            } else {
                ++i;
            }
        }
        if (removed) evdev_rescan(st);

        if (processed) return;
    }
}

const tactus_backend_ops tactus_evdev_ops = {
    .name = "linux-evdev",
    .flags = TACTUS_CAP_MOUSE | TACTUS_CAP_KEYBOARD |
             TACTUS_CAP_WHEEL | TACTUS_CAP_RAW_MOTION,
    .start = evdev_start,
    .stop = evdev_stop,
    .wake = evdev_wake,
    .flush = evdev_flush,
    .wait = evdev_wait,
};
