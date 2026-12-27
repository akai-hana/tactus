/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Optional Linux evdev/uinput integration test.
 *
 * Creates a virtual gamepad/switch with generic buttons, absolute stick, hat
 * axes, and a lid switch, then exercises discovery, initial metadata,
 * capture-entry resync, live normalized frames, synthetic release, and active
 * hotplug removal. Skips cleanly when /dev/uinput or /dev/input is unavailable
 * (or the environment lacks permission).
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "../src/tactus_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(TACTUS_HAS_EVDEV) && defined(__linux__)

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define UINPUT_VENDOR 0x1234u
#define UINPUT_PRODUCT 0x5678u
#define WAIT_TIMEOUT_MS 2000u
#define MAX_EVENTS 512u

static int sleep_ms(unsigned ms) {
    struct timespec ts = {
        .tv_sec = (time_t)(ms / 1000u),
        .tv_nsec = (long)(ms % 1000u) * 1000000L,
    };
    while (nanosleep(&ts, &ts) != 0) {
        if (errno != EINTR) return -1;
    }
    return 0;
}

static int ui_ioctl(int fd, unsigned long request, int value) {
    return ioctl(fd, request, value);
}

static int emit_event(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;
    ssize_t n;
    do {
        n = write(fd, &ev, sizeof(ev));
    } while (n < 0 && errno == EINTR);
    return n == (ssize_t)sizeof(ev) ? 0 : -1;
}

static size_t drain_some(tact *t, tact_event *out, size_t cap) {
    size_t total = 0;
    for (;;) {
        const size_t n = tact_drain(t, out + total, cap - total);
        total += n;
        if (n == 0 || total == cap) break;
    }
    return total;
}

/* Drain the ring but retain only events for the virtual device, avoiding
 * unrelated system devices' resync traffic filling the caller's buffer. */
static size_t wait_device_events(
    tact *t, tact_event *out, size_t cap, uint32_t device_id,
    size_t want) {
    const uint64_t deadline =
        tact_now_ns() + (uint64_t)WAIT_TIMEOUT_MS * 1000000ULL;
    size_t total = 0;
    tact_event batch[128];
    while (total < want && tact_now_ns() < deadline) {
        const size_t n = drain_some(t, batch, 128);
        for (size_t i = 0; i < n; ++i) {
            if (batch[i].device_id == device_id && total < cap) {
                out[total++] = batch[i];
            }
        }
        if (total >= want) break;

        if (n == 0) (void)sleep_ms(2);
    }
    return total;
}

static size_t wait_device_events_timed(
    tact *t, tact_event *out, tact_event_time *out_time,
    size_t cap, uint32_t device_id, size_t want) {
    const uint64_t deadline =
        tact_now_ns() + (uint64_t)WAIT_TIMEOUT_MS * 1000000ULL;
    size_t total = 0;
    tact_event batch[128];
    tact_event_time batch_time[128];
    while (total < want && tact_now_ns() < deadline) {
        size_t n = 0;
        for (;;) {
            const size_t got = tact_drain_timed(
                t, batch + n, batch_time + n, 128 - n);
            n += got;
            if (got == 0 || n == 128) break;
        }
        for (size_t i = 0; i < n; ++i) {
            if (batch[i].device_id == device_id && total < cap) {
                out[total] = batch[i];
                out_time[total] = batch_time[i];
                ++total;
            }
        }
        if (total >= want) break;
        if (n == 0) (void)sleep_ms(2);
    }
    return total;
}

static void drain_quiet(tact *t, tact_event *out, size_t cap) {
    (void)sleep_ms(5);
    for (unsigned pass = 0; pass < 4; ++pass) {
        (void)drain_some(t, out, cap);
        (void)sleep_ms(2);
    }
}

static const tact_event *find_event(
    const tact_event *events, size_t count, uint32_t type,
    uint32_t device_id, uint32_t control_id) {
    for (size_t i = 0; i < count; ++i) {
        if (events[i].type == type &&
            events[i].device_id == device_id &&
            events[i].control_id == control_id) {
            return &events[i];
        }
    }
    return NULL;
}

static const tact_device_info *find_info(
    const tact_device_list *list, uint32_t id) {
    for (uint32_t i = 0; i < list->count; ++i) {
        if (list->items[i].id == id) return &list->items[i];
    }
    return NULL;
}

static const tact_control_info *find_control(
    const tact_device_info *info, tact_control_kind kind,
    tact_control_role role) {
    for (uint32_t i = 0; i < info->control_count; ++i) {
        const tact_control_info *c = &info->controls[i];
        if (c->kind == kind && c->role == role) return c;
    }
    return NULL;
}

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                        \
        }                                                                    \
    } while (0)

#define CHECK_EQ(actual, expected)                                           \
    do {                                                                     \
        const long long _a = (long long)(actual);                            \
        const long long _e = (long long)(expected);                          \
        if (_a != _e) {                                                      \
            fprintf(stderr,                                                  \
                    "FAIL %s:%d: %s == %lld, expected %s == %lld\n",        \
                    __FILE__, __LINE__, #actual, _a, #expected, _e);         \
            return 1;                                                        \
        }                                                                    \
    } while (0)

int main(void) {
    int ui = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (ui < 0) {
        printf("skip evdev_uinput: cannot open /dev/uinput: %s\n",
               strerror(errno));
        return 0;
    }

    int setup_ok = 1;
    setup_ok &= ui_ioctl(ui, UI_SET_EVBIT, EV_KEY) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_EVBIT, EV_ABS) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_EVBIT, EV_SW) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_KEYBIT, BTN_SOUTH) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_KEYBIT, BTN_EAST) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_KEYBIT, BTN_TL) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_KEYBIT, BTN_DPAD_UP) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_ABSBIT, ABS_X) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_ABSBIT, ABS_HAT0X) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_ABSBIT, ABS_HAT0Y) == 0;
    setup_ok &= ui_ioctl(ui, UI_SET_SWBIT, SW_LID) == 0;

    struct uinput_setup setup;
    memset(&setup, 0, sizeof(setup));
    const uint16_t uid_product =
        (uint16_t)((UINPUT_PRODUCT ^ (uint16_t)getpid()) & 0xFFFFu);
    setup.id.bustype = BUS_USB;
    setup.id.vendor = UINPUT_VENDOR;
    setup.id.product = uid_product;
    setup.id.version = 1;
    snprintf(setup.name, sizeof(setup.name), "Tactus Virtual Gamepad");
    setup_ok &= ioctl(ui, UI_DEV_SETUP, &setup) == 0;

    const struct {
        uint16_t code;
        int32_t minimum;
        int32_t maximum;
        int32_t fuzz;
        int32_t flat;
        int32_t resolution;
    } abs_axes[] = {
        {ABS_X, -32768, 32767, 16, 128, 1000},
        {ABS_HAT0X, -1, 1, 0, 0, 0},
        {ABS_HAT0Y, -1, 1, 0, 0, 0},
    };
    for (size_t i = 0; i < sizeof(abs_axes) / sizeof(abs_axes[0]); ++i) {
        struct uinput_abs_setup abs_setup;
        memset(&abs_setup, 0, sizeof(abs_setup));
        abs_setup.code = abs_axes[i].code;
        abs_setup.absinfo.minimum = abs_axes[i].minimum;
        abs_setup.absinfo.maximum = abs_axes[i].maximum;
        abs_setup.absinfo.fuzz = abs_axes[i].fuzz;
        abs_setup.absinfo.flat = abs_axes[i].flat;
        abs_setup.absinfo.resolution = abs_axes[i].resolution;
        setup_ok &= ioctl(ui, UI_ABS_SETUP, &abs_setup) == 0;
    }
    setup_ok &= ioctl(ui, UI_DEV_CREATE) == 0;
    if (!setup_ok) {
        printf("skip evdev_uinput: virtual device setup unavailable: %s\n",
               strerror(errno));
        close(ui);
        return 0;
    }

    /* Seed initial held east button, east hat, and closed lid switch. */
    int rc = emit_event(ui, EV_KEY, BTN_EAST, 1);
    rc |= emit_event(ui, EV_ABS, ABS_HAT0X, 1);
    rc |= emit_event(ui, EV_SW, SW_LID, 1);
    rc |= emit_event(ui, EV_SYN, SYN_REPORT, 0);
    if (rc != 0) {
        (void)ioctl(ui, UI_DEV_DESTROY);
        close(ui);
        printf("skip evdev_uinput: cannot seed virtual device: %s\n",
               strerror(errno));
        return 0;
    }

    tact *t = tact_create(TACT_BACKEND_EVDEV);
    if (!t) {
        (void)ioctl(ui, UI_DEV_DESTROY);
        close(ui);
        fprintf(stderr, "FAIL evdev_uinput: tact_create returned NULL\n");
        return 1;
    }
    const tact_capabilities *caps = tact_capabilities_get(t);
    if (!caps || caps->backend != TACT_BACKEND_EVDEV) {
        printf("skip evdev_uinput: evdev unavailable (%s)\n",
               caps && caps->unavailable_reason
                   ? caps->unavailable_reason : "unknown reason");
        tact_destroy(t);
        (void)ioctl(ui, UI_DEV_DESTROY);
        close(ui);
        return 0;
    }

    uint32_t device_id = 0;
    tact_device_list *list = NULL;
    const uint64_t find_deadline =
        tact_now_ns() + (uint64_t)WAIT_TIMEOUT_MS * 1000000ULL;
    for (;;) {
        list = tact_load_devices(t);
        if (!list) {
            fprintf(stderr, "FAIL evdev_uinput: snapshot allocation failed\n");
            tact_destroy(t);
            (void)ioctl(ui, UI_DEV_DESTROY);
            close(ui);
            return 1;
        }
        for (uint32_t i = 0; i < list->count; ++i) {
            const tact_device_info *d = &list->items[i];
            if (d->vendor_id == UINPUT_VENDOR &&
                d->product_id == uid_product) {
                device_id = d->id;
                break;
            }
        }
        if (device_id != 0 || tact_now_ns() >= find_deadline) break;
        tact_unload_devices(list);
        list = NULL;
        (void)sleep_ms(10);
    }
    if (!list || device_id == 0) {
        if (list) tact_unload_devices(list);
        fprintf(stderr, "FAIL evdev_uinput: virtual device not discovered\n");
        tact_destroy(t);
        (void)ioctl(ui, UI_DEV_DESTROY);
        close(ui);
        return 1;
    }

    const tact_device_info *info = find_info(list, device_id);
    CHECK(info != NULL);
    CHECK((info->class_flags & TACT_DEVICE_CLASS_GAMEPAD) != 0);
    CHECK((info->class_flags & TACT_DEVICE_CLASS_SWITCH) != 0);
    CHECK(strstr(info->name, "Tactus Virtual Gamepad") != NULL);
    CHECK_EQ(info->control_count, 7u);

    const tact_control_info *c_south = find_control(
        info, TACT_CONTROL_KIND_BUTTON, TACT_ROLE_GAMEPAD_SOUTH);
    const tact_control_info *c_east = find_control(
        info, TACT_CONTROL_KIND_BUTTON, TACT_ROLE_GAMEPAD_EAST);
    const tact_control_info *c_tl = find_control(
        info, TACT_CONTROL_KIND_BUTTON,
        TACT_ROLE_GAMEPAD_LEFT_SHOULDER);
    const tact_control_info *c_dpad = find_control(
        info, TACT_CONTROL_KIND_BUTTON,
        TACT_ROLE_GAMEPAD_DPAD_UP);
    const tact_control_info *c_abs = find_control(
        info, TACT_CONTROL_KIND_ABSOLUTE_AXIS,
        TACT_ROLE_GAMEPAD_LEFT_STICK_X);
    const tact_control_info *c_lid = find_control(
        info, TACT_CONTROL_KIND_SWITCH, TACT_ROLE_SWITCH_LID);
    const tact_control_info *c_hat = NULL;
    for (uint32_t i = 0; i < info->control_count; ++i) {
        if (info->controls[i].kind == TACT_CONTROL_KIND_HAT) {
            c_hat = &info->controls[i];
        }
    }
    CHECK(c_south && c_east && c_tl && c_dpad && c_abs && c_lid && c_hat);

    CHECK_EQ(c_south->native_type, EV_KEY);
    CHECK_EQ(c_south->native_code, BTN_SOUTH);
    CHECK_EQ(c_south->value, 0);
    CHECK_EQ(c_south->flags & TACT_CONTROL_FLAG_VALUE_VALID,
             TACT_CONTROL_FLAG_VALUE_VALID);
    CHECK_EQ(c_east->value, 1);
    CHECK_EQ(c_east->flags & TACT_CONTROL_FLAG_VALUE_VALID,
             TACT_CONTROL_FLAG_VALUE_VALID);
    CHECK_EQ(c_tl->value, 0);
    CHECK_EQ(c_dpad->value, 0);

    CHECK_EQ(c_abs->native_type, EV_ABS);
    CHECK_EQ(c_abs->native_code, ABS_X);
    CHECK_EQ(c_abs->min_value, -TACT_AXIS_FULL_SCALE);
    CHECK_EQ(c_abs->max_value, TACT_AXIS_FULL_SCALE);
    CHECK_EQ(c_abs->neutral_value, 0);
    CHECK_EQ(c_abs->flags & TACT_CONTROL_FLAG_BIPOLAR,
             TACT_CONTROL_FLAG_BIPOLAR);
    /* Raw 0 is half a step above the fixed-point center of [-32768,32767]. */
    CHECK_EQ(c_abs->value, 16384);
    CHECK(strcmp(c_abs->unit, "normalized") == 0);

    CHECK_EQ(c_hat->min_value, 0);
    CHECK_EQ(c_hat->max_value, 8);
    CHECK_EQ(c_hat->value, 3); /* hat X=+1 => east */
    CHECK_EQ(c_hat->flags & TACT_CONTROL_FLAG_VALUE_VALID,
             TACT_CONTROL_FLAG_VALUE_VALID);

    CHECK_EQ(c_lid->value, 1);
    CHECK_EQ(c_lid->flags & TACT_CONTROL_FLAG_VALUE_VALID,
             TACT_CONTROL_FLAG_VALUE_VALID);
    const uint32_t id_south = c_south->id;
    const uint32_t id_east = c_east->id;
    const uint32_t id_hat = c_hat->id;
    const uint32_t id_abs = c_abs->id;
    const uint32_t id_lid = c_lid->id;
    tact_unload_devices(list);

    tact_event events[MAX_EVENTS];
    drain_quiet(t, events, MAX_EVENTS);

    /* Capture entry must flush and emit a state resync frame. */
    tact_set_capture(t, 1, 1);
    size_t n = wait_device_events(t, events, MAX_EVENTS, device_id, 7);
    CHECK(n >= 7);
    const tact_event *rs = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_east);
    CHECK(rs != NULL);
    CHECK_EQ(rs->flags,
             TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC);
    CHECK_EQ(rs->value, 1);
    CHECK(rs->frame > 0);
    const uint32_t resync_frame = rs->frame;
    const tact_event *rs_hat = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_hat);
    CHECK(rs_hat != NULL);
    CHECK_EQ(rs_hat->flags,
             TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC);
    CHECK_EQ(rs_hat->value, 3);
    CHECK_EQ(rs_hat->frame, resync_frame);
    const tact_event *rs_abs = find_event(
        events, n, TACT_EVENT_AXIS, device_id, id_abs);
    CHECK(rs_abs != NULL);
    CHECK_EQ(rs_abs->flags,
             TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC);
    CHECK_EQ(rs_abs->value, 16384);
    const tact_event *rs_lid = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_lid);
    CHECK(rs_lid != NULL);
    CHECK_EQ(rs_lid->flags,
             TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC);
    CHECK_EQ(rs_lid->value, 1);
    drain_quiet(t, events, MAX_EVENTS);

    /* Live frame: press south, full right stick, hat south, open lid. */
    rc = emit_event(ui, EV_KEY, BTN_SOUTH, 1);
    rc |= emit_event(ui, EV_ABS, ABS_X, 32767);
    rc |= emit_event(ui, EV_ABS, ABS_HAT0X, 0);
    rc |= emit_event(ui, EV_ABS, ABS_HAT0Y, 1);
    rc |= emit_event(ui, EV_SW, SW_LID, 0);
    rc |= emit_event(ui, EV_SYN, SYN_REPORT, 0);
    CHECK_EQ(rc, 0);

    tact_event_time event_times[MAX_EVENTS];
    n = wait_device_events_timed(
        t, events, event_times, MAX_EVENTS, device_id, 4);
    CHECK(n >= 4);
    tact_backend_info binfo;
    CHECK_EQ(tact_backend_info_get(t, &binfo), 0);
    const int clock_ok = binfo.diagnostics == NULL ||
        strstr(binfo.diagnostics, "EVIOCSCLOCKID") == NULL;
    const uint64_t report_timestamp = events[0].timestamp_ns;
    for (size_t i = 1; i < n; ++i) {
        CHECK_EQ(events[i].timestamp_ns, report_timestamp);
    }
    for (size_t i = 0; i < n; ++i) {
        CHECK_EQ(event_times[i].event_ns, events[i].timestamp_ns);
        CHECK(event_times[i].receipt_ns > 0);
        CHECK_EQ(event_times[i].source,
                 clock_ok ? TACT_TIMESTAMP_KERNEL : TACT_TIMESTAMP_RECEIPT);
        CHECK_EQ(event_times[i].resolution_ns, clock_ok ? 1000u : 0u);
        if (i > 0) {
            CHECK(event_times[i].sequence > event_times[i - 1].sequence);
        }
        if (!clock_ok) {
            CHECK_EQ(event_times[i].event_ns, event_times[i].receipt_ns);
        }
    }
    const tact_event *ev_south = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_south);
    CHECK(ev_south != NULL);
    CHECK_EQ(ev_south->flags, 0u);
    CHECK_EQ(ev_south->value, 1);
    const tact_event *ev_abs = find_event(
        events, n, TACT_EVENT_AXIS, device_id, id_abs);
    CHECK(ev_abs != NULL);
    CHECK_EQ(ev_abs->flags, 0u);
    CHECK_EQ(ev_abs->value, TACT_AXIS_FULL_SCALE);
    const tact_event *ev_hat = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_hat);
    CHECK(ev_hat != NULL);
    CHECK_EQ(ev_hat->value, 5); /* south */
    const tact_event *ev_lid = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_lid);
    CHECK(ev_lid != NULL);
    CHECK_EQ(ev_lid->value, 0);
    CHECK_EQ(ev_south->frame, ev_abs->frame);
    CHECK_EQ(ev_south->frame, ev_hat->frame);
    CHECK_EQ(ev_south->frame, ev_lid->frame);

    /* Release capture: held buttons, hat, and absolute axis neutralize;
     * persistent switch is preserved. */
    tact_set_capture(t, 1, 0);
    n = wait_device_events(t, events, MAX_EVENTS, device_id, 4);
    CHECK(n >= 4);
    const tact_event *rel_east = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_east);
    const tact_event *rel_south = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_south);
    const tact_event *rel_hat = find_event(
        events, n, TACT_EVENT_CONTROL, device_id, id_hat);
    const tact_event *rel_abs = find_event(
        events, n, TACT_EVENT_AXIS, device_id, id_abs);
    CHECK(rel_east && rel_south && rel_hat && rel_abs);
    CHECK_EQ(rel_east->flags, TACT_EVENT_FLAG_SYNTHETIC);
    CHECK_EQ(rel_east->value, 0);
    CHECK_EQ(rel_south->flags, TACT_EVENT_FLAG_SYNTHETIC);
    CHECK_EQ(rel_south->value, 0);
    CHECK_EQ(rel_hat->flags, TACT_EVENT_FLAG_SYNTHETIC);
    CHECK_EQ(rel_hat->value, 0);
    CHECK_EQ(rel_abs->flags, TACT_EVENT_FLAG_SYNTHETIC);
    CHECK_EQ(rel_abs->value, 0);
    CHECK_EQ(rel_east->frame, 0u);
    CHECK_EQ(rel_abs->frame, 0u);
    CHECK(find_event(events, n, TACT_EVENT_CONTROL, device_id,
                     id_lid) == NULL);
    drain_quiet(t, events, MAX_EVENTS);

    /* Release the physical south button while inactive, then re-enter
     * capture so the kernel state matches the neutralized user-space state. */
    rc = emit_event(ui, EV_KEY, BTN_SOUTH, 0);
    rc |= emit_event(ui, EV_SYN, SYN_REPORT, 0);
    CHECK_EQ(rc, 0);
    (void)sleep_ms(5);
    drain_quiet(t, events, MAX_EVENTS);

    /* Re-enter capture, hold south and left stick, then hot-unplug. */
    tact_set_capture(t, 1, 1);
    n = wait_device_events(t, events, MAX_EVENTS, device_id, 7);
    CHECK(n >= 7);
    drain_quiet(t, events, MAX_EVENTS);

    rc = emit_event(ui, EV_KEY, BTN_SOUTH, 1);
    rc |= emit_event(ui, EV_ABS, ABS_X, -32768);
    rc |= emit_event(ui, EV_SYN, SYN_REPORT, 0);
    CHECK_EQ(rc, 0);
    n = wait_device_events(t, events, MAX_EVENTS, device_id, 2);
    CHECK(n >= 2);
    const tact_event *hold_abs = find_event(
        events, n, TACT_EVENT_AXIS, device_id, id_abs);
    CHECK(hold_abs != NULL);
    CHECK_EQ(hold_abs->value, -TACT_AXIS_FULL_SCALE);

    CHECK_EQ(ioctl(ui, UI_DEV_DESTROY), 0);
    close(ui);
    ui = -1;

    /* Neutralization precedes DEVICE_REMOVED; no neutral for the switch. */
    const uint64_t remove_deadline = tact_now_ns() +
                                     (uint64_t)WAIT_TIMEOUT_MS * 1000000ULL;
    size_t remove_total = 0;
    int found_removed = 0;
    tact_event remove_batch[128];
    while (tact_now_ns() < remove_deadline && !found_removed) {
        const size_t got = drain_some(t, remove_batch, 128);
        for (size_t i = 0; i < got; ++i) {
            if (remove_batch[i].device_id != device_id) continue;
            if (remove_total < MAX_EVENTS) {
                events[remove_total++] = remove_batch[i];
            }
            if (remove_batch[i].type == TACT_EVENT_DEVICE_REMOVED) {
                found_removed = 1;
            }
        }
        if (!found_removed && got == 0) (void)sleep_ms(2);
    }
    CHECK(found_removed);
    const tact_event *rem_south = find_event(
        events, remove_total, TACT_EVENT_CONTROL, device_id, id_south);
    const tact_event *rem_abs = find_event(
        events, remove_total, TACT_EVENT_AXIS, device_id, id_abs);
    CHECK(rem_south && rem_abs);
    CHECK_EQ(rem_south->value, 0);
    CHECK_EQ(rem_abs->value, 0);
    /* Kernel evdev may deliver physical releases for held keys/axes before
     * device teardown; those are live (flags 0), while remaining non-neutral
     * controls are synthetically neutralized by the core. Either way the
     * neutral transition must precede DEVICE_REMOVED. */
    size_t south_index = 0;
    size_t abs_index = 0;
    size_t removed_index = 0;
    size_t synthetic_neutrals = 0;
    for (size_t i = 0; i < remove_total; ++i) {
        const tact_event *e = &events[i];
        if (e->type == TACT_EVENT_DEVICE_REMOVED &&
            e->device_id == device_id) {
            removed_index = i;
        } else if (e->type == TACT_EVENT_CONTROL &&
                   e->device_id == device_id &&
                   e->control_id == id_south) {
            CHECK_EQ(e->value, 0);
            south_index = i;
        } else if (e->type == TACT_EVENT_AXIS &&
                   e->device_id == device_id &&
                   e->control_id == id_abs) {
            CHECK_EQ(e->value, 0);
            abs_index = i;
        }
        if (e->type != TACT_EVENT_DEVICE_REMOVED &&
            e->device_id == device_id && e->value == 0 &&
            (e->flags & TACT_EVENT_FLAG_SYNTHETIC) != 0) {
            synthetic_neutrals++;
        }
    }
    CHECK(south_index < removed_index);
    CHECK(abs_index < removed_index);
    CHECK(synthetic_neutrals > 0);
    CHECK(find_event(events, remove_total, TACT_EVENT_CONTROL,
                     device_id, id_lid) == NULL);

    list = tact_load_devices(t);
    CHECK(list != NULL);
    CHECK(find_info(list, device_id) == NULL);
    tact_unload_devices(list);

    tact_destroy(t);
    if (ui >= 0) {
        (void)ioctl(ui, UI_DEV_DESTROY);
        close(ui);
    }
    printf("ok evdev_uinput\n");
    return 0;
}

#else
int main(void) {
    printf("skip evdev_uinput: evdev backend not built\n");
    return 0;
}
#endif
