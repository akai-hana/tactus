/* SPDX-License-Identifier: MPL-2.0 */
/* Linux evdev backend lifecycle, event loop, and host callbacks. */
#include "tactus_evdev_internal.h"


int evdev_has_path(const evdev_state *st, const char *path) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (strcmp(st->devices[i].path, path) == 0) return 1;
    }
    return 0;
}

int evdev_same_node(const evdev_device *dev, const char *path) {
    struct stat node;
    if (stat(path, &node) != 0) return 0;
    return dev->node_dev == node.st_dev &&
        dev->node_ino == node.st_ino &&
        dev->node_rdev == node.st_rdev;
}

int evdev_reserve_device(evdev_state *st, size_t needed) {
    if (needed <= st->device_capacity) return 0;
    size_t next = st->device_capacity ? st->device_capacity : 8;
    while (next < needed) {
        if (next > SIZE_MAX / 2u) return -1;
        next *= 2;
    }
    if (next > SIZE_MAX / sizeof(*st->devices)) return -1;
    evdev_device *grown = (evdev_device *)realloc(
        st->devices, next * sizeof(*grown));
    if (!grown) return -1;
    st->devices = grown;
    st->device_capacity = next;
    return 0;
}

void evdev_remove_at(
    const tact_host *host, evdev_state *st, size_t index) {
    if (index >= st->device_count) return;
    if (st->devices[index].token) {
        tactus_backend_unregister_device(host, st->devices[index].token);
        st->devices[index].token = NULL;
    }
    evdev_free_device(&st->devices[index]);
    st->device_count--;
    if (index != st->device_count) {
        st->devices[index] = st->devices[st->device_count];
    }
    memset(&st->devices[st->device_count], 0, sizeof(st->devices[0]));
    st->devices[st->device_count].fd = -1;
}

void evdev_remove_missing(
    const tact_host *host, evdev_state *st) {
    for (size_t i = st->device_count; i > 0; --i) {
        const size_t index = i - 1u;
        if (!evdev_same_node(&st->devices[index], st->devices[index].path)) {
            evdev_remove_at(host, st, index);
        }
    }
}

DIR *evdev_open_input_dir(void) {
    return opendir(EVDEV_INPUT_DIR);
}

void evdev_scan_dir(
    const tact_host *host, evdev_state *st, DIR *dir) {
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        char path[EVDEV_PATH_CAPACITY];
        const int n = snprintf(
            path, sizeof(path), "%s/%s", EVDEV_INPUT_DIR, entry->d_name);
        if (n <= 0 || (size_t)n >= sizeof(path)) continue;
        if (evdev_has_path(st, path)) continue;
        if (evdev_reserve_device(st, st->device_count + 1) != 0) break;

        evdev_device dev;
        if (evdev_open_device(host, path, &dev) != 0) continue;
        st->devices[st->device_count++] = dev;
    }
}

void evdev_rescan(const tact_host *host, evdev_state *st) {
    evdev_remove_missing(host, st);
    DIR *dir = evdev_open_input_dir();
    if (!dir) return;
    evdev_scan_dir(host, st, dir);
    closedir(dir);
}

void evdev_drain_wake(evdev_state *st) {
    tactus_linux_wake_pipe_reset(st->wake_pipe, &st->wake_pending);
}

int evdev_take_wake(evdev_state *st) {
    return tactus_linux_wake_pipe_take(st->wake_pipe, &st->wake_pending);
}

void evdev_drain_inotify(evdev_state *st) {
    if (st->inotify_fd < 0) return;
    char buf[4096];
    while (read(st->inotify_fd, buf, sizeof(buf)) > 0) {}
}

void evdev_free_state(evdev_state *st) {
    if (!st) return;
    if (st->devices) {
        for (size_t i = 0; i < st->device_count; ++i) {
            evdev_free_device(&st->devices[i]);
        }
    }
    free(st->devices);
    free(st->pollfds);
    free(st->poll_indices);
    if (st->inotify_fd >= 0) close(st->inotify_fd);
    tactus_linux_wake_pipe_close(st->wake_pipe);
    free(st);
}

int evdev_setup_wake_pipe(evdev_state *st) {
    return tactus_linux_wake_pipe_open(st->wake_pipe);
}

int evdev_reserve_poll(evdev_state *st, size_t needed) {
    if (needed <= st->poll_capacity) return 0;
    size_t next = st->poll_capacity ? st->poll_capacity : 16;
    while (next < needed) {
        if (next > SIZE_MAX / 2u) return -1;
        next *= 2;
    }
    if (next > SIZE_MAX / sizeof(*st->pollfds) ||
        next > SIZE_MAX / sizeof(*st->poll_indices)) {
        return -1;
    }
    struct pollfd *new_poll = (struct pollfd *)malloc(
        next * sizeof(*new_poll));
    size_t *new_indices = (size_t *)malloc(next * sizeof(*new_indices));
    if (!new_poll || !new_indices) {
        free(new_poll);
        free(new_indices);
        return -1;
    }
    if (st->poll_capacity > 0) {
        memcpy(new_poll, st->pollfds,
               st->poll_capacity * sizeof(*new_poll));
        memcpy(new_indices, st->poll_indices,
               st->poll_capacity * sizeof(*new_indices));
    }
    free(st->pollfds);
    free(st->poll_indices);
    st->pollfds = new_poll;
    st->poll_indices = new_indices;
    st->poll_capacity = next;
    return 0;
}

int evdev_start(
    const tact_host *host, void **state, char *err, size_t err_cap) {
    tactus_backend_set_timestamp_hint(host, TACT_TIMESTAMP_KERNEL, 1000);
    evdev_state *st = (evdev_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "evdev: state allocation failed");
        return -1;
    }
    st->host = host;
    tactus_linux_wake_pipe_init(st->wake_pipe);
    st->inotify_fd = -1;
    atomic_init(&st->wake_pending, 0);

    if (access(EVDEV_INPUT_DIR, R_OK | X_OK) != 0) {
        snprintf(err, err_cap,
                 "evdev: cannot access %s: %s",
                 EVDEV_INPUT_DIR, strerror(errno));
        evdev_free_state(st);
        return -1;
    }

    DIR *dir = evdev_open_input_dir();
    if (!dir) {
        snprintf(err, err_cap, "evdev: cannot open %s: %s",
                 EVDEV_INPUT_DIR, strerror(errno));
        evdev_free_state(st);
        return -1;
    }

    if (evdev_setup_wake_pipe(st) != 0) {
        snprintf(err, err_cap, "evdev: cannot create wake pipe: %s",
                 strerror(errno));
        closedir(dir);
        evdev_free_state(st);
        return -1;
    }

    st->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (st->inotify_fd < 0) {
        snprintf(err, err_cap, "evdev: inotify init failed: %s",
                 strerror(errno));
        closedir(dir);
        evdev_free_state(st);
        return -1;
    }
    if (inotify_add_watch(
            st->inotify_fd, EVDEV_INPUT_DIR,
            IN_CREATE | IN_ATTRIB | IN_DELETE | IN_MOVED_TO |
            IN_MOVED_FROM | IN_DELETE_SELF | IN_MOVE_SELF) < 0) {
        snprintf(err, err_cap, "evdev: cannot watch %s: %s",
                 EVDEV_INPUT_DIR, strerror(errno));
        closedir(dir);
        evdev_free_state(st);
        return -1;
    }

    evdev_scan_dir(host, st, dir);
    closedir(dir);

    *state = st;
    return 0;
}

void evdev_stop(void *state) {
    evdev_state *st = (evdev_state *)state;
    if (!st) return;
    evdev_free_state(st);
}

void evdev_wake(void *state) {
    evdev_state *st = (evdev_state *)state;
    if (!st) return;
    tactus_linux_wake_pipe_signal(st->wake_pipe, &st->wake_pending);
}

int evdev_drain_fd(int fd) {
    struct input_event events[64];
    for (;;) {
        const ssize_t n = read(fd, events, sizeof(events));
        if (n > 0) continue;
        if (n == 0) return -1;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        return -1;
    }
}

void evdev_flush(void *state) {
    evdev_state *st = (evdev_state *)state;
    if (!st) return;

    for (size_t i = st->device_count; i > 0; --i) {
        const size_t index = i - 1u;
        evdev_device *dev = &st->devices[index];
        evdev_clear_frame(dev);
        dev->discard_until_syn = 0;
        if (dev->fd >= 0 && evdev_drain_fd(dev->fd) != 0) {
            evdev_remove_at(st->host, st, index);
        }
    }
    evdev_drain_inotify(st);
    evdev_rescan(st->host, st);
}

void evdev_sync_state(void *state) {
    evdev_state *st = (evdev_state *)state;
    if (!st) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        evdev_submit_sync(
            st->host, &st->devices[i], TACT_EVENT_FLAG_RESYNC);
    }
}

int evdev_read_device(
    const tact_host *host, evdev_device *dev) {
    struct input_event events[64];
    for (;;) {
        const ssize_t n = read(dev->fd, events, sizeof(events));
        if (n > 0) {
            const size_t count = (size_t)n / sizeof(events[0]);
            for (size_t i = 0; i < count; ++i) {
                evdev_handle_event(host, dev, &events[i]);
            }
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
        return -1;
    }
}

void evdev_wait(void *state, int timeout_ms) {
    evdev_state *st = (evdev_state *)state;
    if (!st) return;

    tactus_linux_poll_deadline deadline;
    tactus_linux_poll_deadline_init(&deadline, timeout_ms);
    for (;;) {
        if (tactus_backend_stopping(st->host)) return;
        if (evdev_take_wake(st)) return;

        if (evdev_reserve_poll(st, 2u + st->device_count) != 0) return;
        size_t nfds = 0;
        st->pollfds[nfds++] = (struct pollfd){
            .fd = st->wake_pipe[0], .events = POLLIN, .revents = 0};
        const size_t inotify_slot = nfds;
        if (st->inotify_fd >= 0) {
            st->pollfds[nfds++] = (struct pollfd){
                .fd = st->inotify_fd, .events = POLLIN, .revents = 0};
        }
        const size_t device_first = nfds;
        for (size_t i = 0; i < st->device_count; ++i) {
            if (st->devices[i].fd < 0) continue;
            st->poll_indices[nfds] = i;
            st->pollfds[nfds] = (struct pollfd){
                .fd = st->devices[i].fd, .events = POLLIN, .revents = 0};
            nfds++;
        }

        const int timeout = tactus_linux_poll_timeout(&deadline);
        const int rc = poll(st->pollfds, nfds, timeout);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (rc == 0) return;

        if ((st->pollfds[0].revents & POLLIN) != 0) {
            evdev_drain_wake(st);
            return;
        }
        if ((st->pollfds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
            return;
        }

        if (st->inotify_fd >= 0) {
            const short inotify_revents =
                st->pollfds[inotify_slot].revents;
            if ((inotify_revents & POLLIN) != 0) {
                evdev_drain_inotify(st);
                evdev_rescan(st->host, st);
                return;
            }
            if ((inotify_revents &
                 (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                evdev_drain_inotify(st);
                evdev_rescan(st->host, st);
                return;
            }
        }

        int processed = 0;
        /* Walk devices in descending index order so swap-removal only moves
         * entries whose poll slots have already been handled. */
        for (size_t slot = nfds; slot > device_first; --slot) {
            const size_t poll_index = slot - 1u;
            const size_t device_index = st->poll_indices[poll_index];
            if (device_index >= st->device_count) continue;
            const short revents = st->pollfds[poll_index].revents;
            if (revents == 0) continue;
            processed = 1;

            evdev_device *dev = &st->devices[device_index];
            int dead = 0;
            if ((revents & POLLIN) != 0) {
                if (evdev_read_device(st->host, dev) != 0) dead = 1;
            }
            if ((revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) dead = 1;
            if (dead) evdev_remove_at(st->host, st, device_index);
        }

        if (processed) return;
    }
}

evdev_device *evdev_find_by_device_id(
    evdev_state *st, uint32_t device_id) {
    if (!st || device_id == 0) return NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        evdev_device *dev = &st->devices[i];
        if (dev->token && tactus_backend_device_id(st->host, dev->token) == device_id) return dev;
    }
    return NULL;
}

int evdev_output_scalar(
    void *state, uint32_t device_id, uint32_t output_id, int32_t value) {
    evdev_state *st = (evdev_state *)state;
    evdev_device *dev = evdev_find_by_device_id(st, device_id);
    if (!dev || output_id == 0 || output_id > dev->output_count) return -1;
    const evdev_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACT_OUTPUT_KIND_LED) return -1;
    return tactus_linux_output_led(
        dev->fd, dev->writable,
        output->native_type, output->native_code, value);
}

int evdev_rumble(
    void *state, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms) {
    evdev_state *st = (evdev_state *)state;
    evdev_device *dev = evdev_find_by_device_id(st, device_id);
    if (!dev || dev->fd < 0 || !dev->writable) return -1;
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
        dev->fd, dev->writable, &dev->ff_uploaded, &dev->ff_effect_id,
        low, high, duration_ms);
}

const tact_backend_ops tactus_evdev_ops = {
    .abi_version = TACT_BACKEND_ABI_VERSION,
    .name = "linux-evdev",
    .flags = TACT_FEATURE_HOTPLUG | TACT_FEATURE_STATE_QUERY |
        TACT_FEATURE_CONTACTS | TACT_FEATURE_OUTPUT |
        TACT_FEATURE_FRAME_GROUPING | TACT_FEATURE_GAMEPAD |
        TACT_FEATURE_OUTPUT_LED | TACT_FEATURE_OUTPUT_RUMBLE,
    .start = evdev_start,
    .stop = evdev_stop,
    .wake = evdev_wake,
    .flush = evdev_flush,
    .sync_state = evdev_sync_state,
    .wait = evdev_wait,
    .output_scalar = evdev_output_scalar,
    .rumble = evdev_rumble,
};
