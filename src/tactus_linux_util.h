/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Shared Linux backend helpers (internal, not installed): non-blocking wake
 * pipes and evdev output/force-feedback writes used by evdev, Wayland, and
 * X11. Keeping these in one utility avoids subtly different pipe/FF behavior.
 */
#ifndef TACTUS_LINUX_UTIL_H
#define TACTUS_LINUX_UTIL_H

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <linux/input.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef FF_RUMBLE
#define FF_RUMBLE 0x50
#endif

/* Monotonic poll deadline shared by the Linux backends. timeout_ms uses the
 * backend wait contract: negative = indefinite, positive = bounded, 0 = poll. */
typedef struct tactus_linux_poll_deadline {
    int finite;
    struct timespec at;
} tactus_linux_poll_deadline;

static inline void tactus_linux_poll_deadline_init(
    tactus_linux_poll_deadline *deadline, int timeout_ms) {
    deadline->finite = timeout_ms >= 0;
    if (!deadline->finite) return;
    (void)clock_gettime(CLOCK_MONOTONIC, &deadline->at);
    deadline->at.tv_sec += (time_t)(timeout_ms / 1000);
    deadline->at.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline->at.tv_nsec >= 1000000000L) {
        deadline->at.tv_sec += 1;
        deadline->at.tv_nsec -= 1000000000L;
    }
}

/* Returns -1 for an indefinite wait, otherwise remaining milliseconds
 * rounded up (0 once the deadline has expired). */
static inline int tactus_linux_poll_timeout(
    const tactus_linux_poll_deadline *deadline) {
    if (!deadline->finite) return -1;
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t sec = (int64_t)deadline->at.tv_sec - (int64_t)now.tv_sec;
    const int64_t nsec =
        (int64_t)deadline->at.tv_nsec - (int64_t)now.tv_nsec;
    const int64_t remaining_ns = sec * 1000000000LL + nsec;
    if (remaining_ns <= 0) return 0;
    const int64_t ms = (remaining_ns + 999999LL) / 1000000LL;
    return ms > INT_MAX ? INT_MAX : (int)ms;
}

static inline void tactus_linux_wake_pipe_init(int wake_pipe[2]) {
    wake_pipe[0] = -1;
    wake_pipe[1] = -1;
}

static inline int tactus_linux_wake_pipe_open(int wake_pipe[2]) {
    if (pipe(wake_pipe) != 0) {
        wake_pipe[0] = -1;
        wake_pipe[1] = -1;
        return -1;
    }
    for (int i = 0; i < 2; ++i) {
        const int flags = fcntl(wake_pipe[i], F_GETFL, 0);
        if (flags >= 0) {
            (void)fcntl(wake_pipe[i], F_SETFL, flags | O_NONBLOCK);
        }
        const int fdflags = fcntl(wake_pipe[i], F_GETFD, 0);
        if (fdflags >= 0) {
            (void)fcntl(wake_pipe[i], F_SETFD, fdflags | FD_CLOEXEC);
        }
    }
    return 0;
}

static inline void tactus_linux_wake_pipe_close(int wake_pipe[2]) {
    if (wake_pipe[0] >= 0) close(wake_pipe[0]);
    if (wake_pipe[1] >= 0) close(wake_pipe[1]);
    wake_pipe[0] = -1;
    wake_pipe[1] = -1;
}

static inline void tactus_linux_wake_pipe_drain(int wake_pipe[2]) {
    if (wake_pipe[0] < 0) return;
    unsigned char buf[64];
    while (read(wake_pipe[0], buf, sizeof(buf)) > 0) {}
}

static inline void tactus_linux_wake_pipe_signal(
    int wake_pipe[2], _Atomic int *pending) {
    if (wake_pipe[1] < 0 || !pending) return;
    if (atomic_exchange_explicit(pending, 1, memory_order_acq_rel) != 0) {
        return;
    }
    const unsigned char byte = 1;
    while (write(wake_pipe[1], &byte, 1) < 0 && errno == EINTR) {}
}

static inline void tactus_linux_wake_pipe_reset(
    int wake_pipe[2], _Atomic int *pending) {
    if (pending) {
        (void)atomic_exchange_explicit(pending, 0, memory_order_acq_rel);
    }
    tactus_linux_wake_pipe_drain(wake_pipe);
}

static inline int tactus_linux_wake_pipe_take(
    int wake_pipe[2], _Atomic int *pending) {
    if (!pending ||
        !atomic_load_explicit(pending, memory_order_acquire)) {
        return 0;
    }
    if (!atomic_exchange_explicit(pending, 0, memory_order_acq_rel)) {
        return 0;
    }
    tactus_linux_wake_pipe_drain(wake_pipe);
    return 1;
}

static inline int tactus_linux_write_event(
    int fd, int writable, uint16_t type, uint16_t code, int32_t value) {
    if (fd < 0 || !writable) return -1;
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;
    const struct input_event sync = {
        .type = EV_SYN, .code = SYN_REPORT, .value = 0,
    };
    ssize_t written;
    do {
        written = write(fd, &ev, sizeof(ev));
    } while (written < 0 && errno == EINTR);
    if (written != (ssize_t)sizeof(ev)) return -1;
    do {
        written = write(fd, &sync, sizeof(sync));
    } while (written < 0 && errno == EINTR);
    return written == (ssize_t)sizeof(sync) ? 0 : -1;
}

static inline int tactus_linux_output_led(
    int fd, int writable, uint32_t native_type, uint32_t native_code,
    int32_t value) {
    if (native_type != EV_LED) return -1;
    return tactus_linux_write_event(
        fd, writable, EV_LED, (uint16_t)native_code, value != 0 ? 1 : 0);
}

/* Upload or release a single rumble effect for the current frame. */
static inline int tactus_linux_rumble_apply(
    int fd, int writable, int *ff_uploaded, int16_t *ff_effect_id,
    int32_t low, int32_t high, uint32_t duration_ms) {
    if (fd < 0 || !writable || !ff_uploaded || !ff_effect_id) return -1;
    if (duration_ms == 0 || (low <= 0 && high <= 0)) {
        if (!*ff_uploaded || *ff_effect_id < 0) return 0;
        if (tactus_linux_write_event(
                fd, writable, EV_FF, (uint16_t)*ff_effect_id, 0) != 0) {
            return -1;
        }
        (void)ioctl(fd, EVIOCRMFF, (int)*ff_effect_id);
        *ff_uploaded = 0;
        *ff_effect_id = -1;
        return 0;
    }
    struct ff_effect effect;
    memset(&effect, 0, sizeof(effect));
    effect.type = FF_RUMBLE;
    effect.id = *ff_uploaded ? *ff_effect_id : (int16_t)-1;
    effect.replay.length = (uint16_t)(duration_ms > 65535u
        ? 65535u : duration_ms);
    effect.replay.delay = 0;
    effect.u.rumble.strong_magnitude =
        (uint16_t)(low < 0 ? 0 : (low > 65535 ? 65535 : low));
    effect.u.rumble.weak_magnitude =
        (uint16_t)(high < 0 ? 0 : (high > 65535 ? 65535 : high));
    if (ioctl(fd, EVIOCSFF, &effect) < 0) return -1;
    *ff_effect_id = effect.id;
    *ff_uploaded = 1;
    return tactus_linux_write_event(
        fd, writable, EV_FF, (uint16_t)effect.id, 1);
}

#endif /* TACTUS_LINUX_UTIL_H */
