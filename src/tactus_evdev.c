/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux evdev generic raw input backend.
 *
 * Runs on the input thread: opens readable /dev/input/event* devices, watches
 * /dev/input for hotplug via inotify, and blocks in poll() on device
 * descriptors, inotify, and a wake pipe. Every advertised control class is
 * exposed through generic device/control descriptors: keyboard/media keys,
 * pointer buttons and relative axes, gamepad/joystick buttons and absolute
 * axes, hats, switches, generic vendor controls, protocol-B multi-touch
 * contacts, keyboard LED outputs, and force-feedback rumble. Multi-touch
 * aggregate axes are consumed into normalized contact events instead of
 * being exposed as ordinary controls. Keyboard identity is physical/HID
 * based with no active-layout translation (TACT_CAP_TEXT is not offered).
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
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "tactus_linux_map.h"

#include <linux/input.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef REL_WHEEL_HI_RES
#define REL_WHEEL_HI_RES 0x0b
#endif
#ifndef REL_HWHEEL_HI_RES
#define REL_HWHEEL_HI_RES 0x0c
#endif

#define EVDEV_MAX_HATS 4u
#define EVDEV_INPUT_DIR "/dev/input"
#define EVDEV_PATH_CAPACITY 128u
#define EVDEV_KEY_BITS ((KEY_MAX / 8u) + 2u)
#define EVDEV_REL_BITS ((REL_MAX / 8u) + 2u)
#define EVDEV_ABS_BITS ((ABS_MAX / 8u) + 2u)
#define EVDEV_SW_BITS ((SW_MAX / 8u) + 2u)
#define EVDEV_LED_BITS ((LED_MAX / 8u) + 2u)
#define EVDEV_FF_BITS ((FF_MAX / 8u) + 2u)

#ifndef MT_TOOL_FINGER
#define MT_TOOL_FINGER 0
#endif
#ifndef MT_TOOL_PEN
#define MT_TOOL_PEN 1
#endif
#ifndef MT_TOOL_PALM
#define MT_TOOL_PALM 2
#endif
#ifndef FF_RUMBLE
#define FF_RUMBLE 0x50
#endif

typedef struct evdev_control_map {
    uint32_t id;
    uint32_t native_type;
    uint32_t native_code;
    tact_control_kind kind;
    tact_control_role role;

    /* Absolute axis source logical bounds and target normalized bounds. */
    int32_t logical_min;
    int32_t logical_max;
    int32_t range_min;
    int32_t range_max;

    /* Pending per-frame state; frame_index is -1 when not in this frame. */
    int frame_index;
    int64_t relative_total;
} evdev_control_map;

typedef struct evdev_output_map {
    uint32_t id;
    tact_output_kind kind;
    uint32_t native_type;
    uint32_t native_code;
    int32_t min_value;
    int32_t max_value;
    uint32_t report_size;
} evdev_output_map;

typedef struct evdev_mt_slot {
    int active;
    int ending;
    int pending_phase;
    int32_t tracking_id;
    int32_t x_raw;
    int32_t y_raw;
    int32_t pressure_raw;
    int32_t tilt_x_raw;
    int32_t tilt_y_raw;
    int32_t tool_code;
} evdev_mt_slot;

typedef struct evdev_device {
    int fd;
    int writable;
    char path[EVDEV_PATH_CAPACITY];
    dev_t node_dev;
    ino_t node_ino;
    dev_t node_rdev;

    int wheel_hi_res;
    int hwheel_hi_res;
    int discard_until_syn;
    int clock_monotonic;
    tactus_device_token *token;

    evdev_control_map *controls;
    size_t control_count;
    size_t control_capacity;

    uint32_t hat_control_id[EVDEV_MAX_HATS];
    int hat_has_x[EVDEV_MAX_HATS];
    int hat_has_y[EVDEV_MAX_HATS];
    int32_t hat_raw_x[EVDEV_MAX_HATS];
    int32_t hat_raw_y[EVDEV_MAX_HATS];
    int hat_dirty[EVDEV_MAX_HATS];
    int hat_frame_index[EVDEV_MAX_HATS];

    /* Protocol-B multi-touch contact state. */
    int has_mt;
    uint32_t max_contacts;
    uint32_t mt_current_slot;
    int mt_has_tracking;
    int mt_has_x;
    int mt_has_y;
    int mt_has_pressure;
    int mt_has_tilt_x;
    int mt_has_tilt_y;
    struct input_absinfo mt_x_info;
    struct input_absinfo mt_y_info;
    struct input_absinfo mt_pressure_info;
    struct input_absinfo mt_tilt_x_info;
    struct input_absinfo mt_tilt_y_info;
    evdev_mt_slot mt_slots[TACTUS_MAX_CONTACTS];

    /* Output descriptors and native code mapping. */
    evdev_output_map *outputs;
    size_t output_count;
    size_t output_capacity;
    int ff_uploaded;
    int16_t ff_effect_id;

    /* Pending entries for the current SYN_REPORT frame. */
    tactus_frame_entry *pending;
    size_t pending_count;
    size_t pending_capacity;
} evdev_device;

typedef struct evdev_state {
    evdev_device *devices;
    size_t device_count;
    size_t device_capacity;

    int wake_pipe[2];
    int inotify_fd;
    _Atomic int wake_pending;

    struct pollfd *pollfds;
    size_t *poll_indices;
    size_t poll_capacity;
} evdev_state;

static int evdev_bit_set(const uint8_t *bits, size_t bits_len, unsigned bit) {
    const size_t byte = bit / 8u;
    if (byte >= bits_len) return 0;
    return (bits[byte] >> (bit % 8u)) & 1u;
}

static int evdev_any_bits(const uint8_t *bits, size_t bits_len) {
    for (size_t i = 0; i < bits_len; ++i) {
        if (bits[i] != 0) return 1;
    }
    return 0;
}

tact_control_role tactus_evdev_button_to_role(unsigned button) {
    return tactus_linux_button_to_role(button);
}

tact_control_role tactus_evdev_keycode_to_role(unsigned code) {
    return tactus_linux_keycode_to_role(code);
}

tact_control_role tactus_evdev_gamepad_button_to_role(unsigned button) {
    return tactus_linux_gamepad_button_to_role(button);
}

uint32_t tactus_evdev_keycode_to_hid_usage(unsigned code) {
    return tactus_linux_keycode_to_hid_usage(code);
}

uint32_t tactus_evdev_media_keycode_to_hid_usage(unsigned code) {
    return tactus_linux_media_keycode_to_hid_usage(code);
}

static int evdev_hat_code(unsigned code, unsigned *hat, int *is_y) {
    if (code < ABS_HAT0X || code > ABS_HAT3Y) return 0;
    *hat = (code - ABS_HAT0X) / 2u;
    *is_y = (int)((code - ABS_HAT0X) & 1u);
    return *hat < EVDEV_MAX_HATS;
}

static int evdev_is_mt_abs(unsigned code) {
    return code >= ABS_MT_SLOT && code <= ABS_MT_TOOL_Y;
}

static int evdev_skip_key(unsigned code) {
    if (code == KEY_RESERVED) return 1;
    /* Contact/tool-state pseudo buttons belong to future touch/tool layers. */
    if (code >= BTN_TOOL_PEN && code <= BTN_TOOL_LENS) return 1;
    switch (code) {
        case BTN_TOOL_QUINTTAP:
        case BTN_TOUCH:
        case BTN_TOOL_DOUBLETAP:
        case BTN_TOOL_TRIPLETAP:
        case BTN_TOOL_QUADTAP:
            return 1;
        default:
            return 0;
    }
}

enum evdev_key_category {
    EVDEV_KEY_CATEGORY_NONE = 0,
    EVDEV_KEY_CATEGORY_KEYBOARD,
    EVDEV_KEY_CATEGORY_MEDIA,
    EVDEV_KEY_CATEGORY_POINTER_BUTTON,
    EVDEV_KEY_CATEGORY_GAMEPAD_BUTTON,
    EVDEV_KEY_CATEGORY_JOYSTICK_BUTTON,
    EVDEV_KEY_CATEGORY_TABLET_BUTTON,
    EVDEV_KEY_CATEGORY_OTHER,
};

static enum evdev_key_category evdev_key_kind(
    unsigned code, tact_control_role *role_out,
    uint32_t *usage_page, uint32_t *usage) {
    tact_control_role role = tactus_linux_button_to_role(code);
    if (role != TACT_ROLE_NONE) {
        uint32_t usage_value = 0;
        switch (role) {
            case TACT_ROLE_POINTER_BUTTON_LEFT: usage_value = 1; break;
            case TACT_ROLE_POINTER_BUTTON_RIGHT: usage_value = 2; break;
            case TACT_ROLE_POINTER_BUTTON_MIDDLE: usage_value = 3; break;
            case TACT_ROLE_POINTER_BUTTON_BACK: usage_value = 4; break;
            case TACT_ROLE_POINTER_BUTTON_FORWARD: usage_value = 5; break;
            default: break;
        }
        *role_out = role;
        *usage_page = 0x09;
        *usage = usage_value;
        return EVDEV_KEY_CATEGORY_POINTER_BUTTON;
    }

    role = tactus_linux_gamepad_button_to_role(code);
    if (role != TACT_ROLE_NONE) {
        *role_out = role;
        *usage_page = 0x09;
        *usage = 0;
        return EVDEV_KEY_CATEGORY_GAMEPAD_BUTTON;
    }

    role = tactus_linux_keycode_to_role(code);
    *role_out = role;
    if (role >= TACT_ROLE_KEY_A && role <= TACT_ROLE_KEY_MENU) {
        *usage_page = 0x07;
        *usage = tactus_linux_keycode_to_hid_usage(code);
        return EVDEV_KEY_CATEGORY_KEYBOARD;
    }
    if (role >= TACT_ROLE_MEDIA_PLAY_PAUSE &&
        role <= TACT_ROLE_MEDIA_MUTE) {
        *usage_page = 0x0c;
        *usage = tactus_linux_media_keycode_to_hid_usage(code);
        return EVDEV_KEY_CATEGORY_MEDIA;
    }

    *usage_page = code < BTN_MISC ? 0x07u : 0x09u;
    *usage = code < BTN_MISC ? tactus_linux_keycode_to_hid_usage(code) : 0;
    if (code < BTN_MISC) return EVDEV_KEY_CATEGORY_KEYBOARD;
    if (code >= BTN_GAMEPAD && code <= BTN_THUMBR) {
        return EVDEV_KEY_CATEGORY_GAMEPAD_BUTTON;
    }
    if (code >= BTN_JOYSTICK && code <= BTN_DEAD) {
        return EVDEV_KEY_CATEGORY_JOYSTICK_BUTTON;
    }
    if (code >= BTN_DIGI && code < BTN_WHEEL) {
        return EVDEV_KEY_CATEGORY_TABLET_BUTTON;
    }
    return EVDEV_KEY_CATEGORY_OTHER;
}

static uint32_t evdev_abs_hid_usage(unsigned code) {
    switch (code) {
        case ABS_X: return 0x30u;
        case ABS_Y: return 0x31u;
        case ABS_Z: return 0x32u;
        case ABS_RX: return 0x33u;
        case ABS_RY: return 0x34u;
        case ABS_RZ: return 0x35u;
        case ABS_THROTTLE: return 0x36u;
        case ABS_RUDDER: return 0x37u;
        case ABS_WHEEL: return 0x38u;
        default: return 0;
    }
}

static tact_control_role evdev_abs_role(unsigned code, int gamepad,
                                          int joystick) {
    if (gamepad) {
        switch (code) {
            case ABS_X: return TACT_ROLE_GAMEPAD_LEFT_STICK_X;
            case ABS_Y: return TACT_ROLE_GAMEPAD_LEFT_STICK_Y;
            case ABS_RX: return TACT_ROLE_GAMEPAD_RIGHT_STICK_X;
            case ABS_RY: return TACT_ROLE_GAMEPAD_RIGHT_STICK_Y;
            case ABS_Z: return TACT_ROLE_GAMEPAD_LEFT_TRIGGER;
            case ABS_RZ: return TACT_ROLE_GAMEPAD_RIGHT_TRIGGER;
            default: return TACT_ROLE_NONE;
        }
    }
    if (joystick) {
        switch (code) {
            case ABS_X: return TACT_ROLE_JOYSTICK_X;
            case ABS_Y: return TACT_ROLE_JOYSTICK_Y;
            case ABS_Z: return TACT_ROLE_JOYSTICK_Z;
            case ABS_RX: return TACT_ROLE_JOYSTICK_RX;
            case ABS_RY: return TACT_ROLE_JOYSTICK_RY;
            case ABS_RZ: return TACT_ROLE_JOYSTICK_RZ;
            case ABS_THROTTLE: return TACT_ROLE_JOYSTICK_SLIDER;
            case ABS_WHEEL: return TACT_ROLE_JOYSTICK_WHEEL;
            default: return TACT_ROLE_NONE;
        }
    }
    return TACT_ROLE_NONE;
}

static void evdev_free_device(evdev_device *dev) {
    if (!dev) return;
    if (dev->fd >= 0) close(dev->fd);
    free(dev->controls);
    free(dev->outputs);
    free(dev->pending);
    memset(dev, 0, sizeof(*dev));
    dev->fd = -1;
}

static int evdev_reserve_pending(evdev_device *dev, size_t needed) {
    if (needed <= dev->pending_capacity) return 0;
    size_t next = dev->pending_capacity ? dev->pending_capacity : 16;
    while (next < needed) {
        if (next > SIZE_MAX / 2u) return -1;
        next *= 2;
    }
    if (next > SIZE_MAX / sizeof(*dev->pending)) return -1;
    tactus_frame_entry *grown = (tactus_frame_entry *)realloc(
        dev->pending, next * sizeof(*grown));
    if (!grown) return -1;
    dev->pending = grown;
    dev->pending_capacity = next;
    return 0;
}

static int evdev_push_entry(
    evdev_device *dev, uint32_t control_id, int32_t value, uint32_t flags) {
    if (control_id == 0) return 0;
    if (evdev_reserve_pending(dev, dev->pending_count + 1) != 0) return -1;
    dev->pending[dev->pending_count++] = (tactus_frame_entry){
        .control_id = control_id,
        .value = value,
        .flags = flags,
    };
    return 0;
}

static void evdev_clear_frame(evdev_device *dev) {
    for (size_t i = 0; i < dev->control_count; ++i) {
        dev->controls[i].frame_index = -1;
        dev->controls[i].relative_total = 0;
    }
    for (size_t h = 0; h < EVDEV_MAX_HATS; ++h) {
        dev->hat_dirty[h] = 0;
        dev->hat_frame_index[h] = -1;
    }
    dev->pending_count = 0;
}

static evdev_control_map *evdev_find_control(
    evdev_device *dev, uint32_t native_type, uint32_t native_code) {
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].native_type == native_type &&
            dev->controls[i].native_code == native_code) {
            return &dev->controls[i];
        }
    }
    return NULL;
}

static int32_t evdev_clamp_i32(int64_t value) {
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int32_t)value;
}

static int evdev_queue_discrete(
    evdev_device *dev, evdev_control_map *control, int32_t value) {
    if (!control) return 0;
    if (control->frame_index < 0) {
        if (evdev_reserve_pending(dev, dev->pending_count + 1) != 0) return -1;
        control->frame_index = (int)dev->pending_count;
        dev->pending[dev->pending_count++] = (tactus_frame_entry){
            .control_id = control->id,
            .value = value,
            .flags = 0,
        };
    } else {
        dev->pending[control->frame_index].value = value;
    }
    return 0;
}

static int evdev_queue_relative(
    evdev_device *dev, evdev_control_map *control, int64_t delta) {
    if (!control) return 0;
    if (control->frame_index < 0) {
        if (evdev_reserve_pending(dev, dev->pending_count + 1) != 0) return -1;
        control->frame_index = (int)dev->pending_count;
        control->relative_total = 0;
        dev->pending[dev->pending_count++] = (tactus_frame_entry){
            .control_id = control->id,
            .value = 0,
            .flags = 0,
        };
    }
    if (delta > 0 && control->relative_total > INT64_MAX - delta) {
        control->relative_total = INT64_MAX;
    } else if (delta < 0 && control->relative_total < INT64_MIN - delta) {
        control->relative_total = INT64_MIN;
    } else {
        control->relative_total += delta;
    }
    dev->pending[control->frame_index].value =
        evdev_clamp_i32(control->relative_total);
    return 0;
}

static int evdev_queue_hat(evdev_device *dev, unsigned hat) {
    if (hat >= EVDEV_MAX_HATS || dev->hat_control_id[hat] == 0) return 0;
    if (dev->hat_frame_index[hat] < 0) {
        if (evdev_reserve_pending(dev, dev->pending_count + 1) != 0) return -1;
        dev->hat_frame_index[hat] = (int)dev->pending_count;
        dev->pending[dev->pending_count++] = (tactus_frame_entry){
            .control_id = dev->hat_control_id[hat],
            .value = 0,
            .flags = 0,
        };
    }
    dev->hat_dirty[hat] = 1;
    return 0;
}

static int32_t evdev_hat_value(int32_t raw_x, int32_t raw_y) {
    const int x = (raw_x > 0) - (raw_x < 0);
    const int y = (raw_y > 0) - (raw_y < 0);
    static const int8_t table[3][3] = {
        /* x: -1, 0, +1 */
        { 8, 1, 2 }, /* y = -1 (north) => NW, N, NE */
        { 7, 0, 3 }, /* y =  0         => W, neutral, E */
        { 6, 5, 4 }, /* y = +1 (south) => SW, S, SE */
    };
    return table[y + 1][x + 1];
}

static int evdev_abs_to_value(
    const evdev_control_map *control, int32_t raw, int32_t *out) {
    return tactus_normalize_axis(
        raw, control->logical_min, control->logical_max,
        control->range_min, control->range_max, out);
}

int tactus_evdev_timestamp_from_input_event(
    int64_t tv_sec, int64_t tv_usec, uint64_t *out_ns) {
    return tactus_timestamp_from_timespec(tv_sec, tv_usec, out_ns);
}

static tactus_submit_time evdev_make_report_time(
    const evdev_device *dev, const struct input_event *sync_event) {
    tactus_submit_time time;
    memset(&time, 0, sizeof(time));
    time.receipt_ns = tact_now_ns();
    uint64_t native = 0;
    if (dev && dev->clock_monotonic && sync_event &&
        tactus_evdev_timestamp_from_input_event(
            (int64_t)sync_event->time.tv_sec,
            (int64_t)sync_event->time.tv_usec, &native) &&
        native != 0) {
        time.event_ns = native;
        time.source = TACT_TIMESTAMP_KERNEL;
        time.resolution_ns = 1000;
    } else {
        time.event_ns = time.receipt_ns;
        time.source = TACT_TIMESTAMP_RECEIPT;
        time.resolution_ns = 0;
    }
    return time;
}

static tactus_submit_time evdev_make_receipt_time(void) {
    tactus_submit_time time;
    memset(&time, 0, sizeof(time));
    const uint64_t now = tact_now_ns();
    time.event_ns = now;
    time.receipt_ns = now;
    time.source = TACT_TIMESTAMP_RECEIPT;
    time.resolution_ns = 0;
    return time;
}

static void evdev_submit_frame(
    tact *core, evdev_device *dev, const tactus_submit_time *time) {
    if (!dev->token) {
        evdev_clear_frame(dev);
        return;
    }
    for (unsigned h = 0; h < EVDEV_MAX_HATS; ++h) {
        if (!dev->hat_dirty[h]) continue;
        if (dev->hat_frame_index[h] >= 0) {
            dev->pending[dev->hat_frame_index[h]].value = evdev_hat_value(
                dev->hat_raw_x[h], dev->hat_raw_y[h]);
        }
    }
    if (dev->pending_count > 0) {
        tactus_core_submit_frame_timed(
            core, dev->token, time, 0, dev->pending, dev->pending_count);
    }
    evdev_clear_frame(dev);
}

/* Query current kernel state for all controls on one device and submit a
 * RESYNC frame. Used on capture entry/sync_state and after SYN_DROPPED. */
static int evdev_submit_sync(
    tact *core, evdev_device *dev, uint32_t flags) {
    if (!dev->token || dev->fd < 0) return -1;
    evdev_clear_frame(dev);

    int have_keys = 0;
    int have_switches = 0;
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].native_type == EV_KEY) have_keys = 1;
        if (dev->controls[i].native_type == EV_SW) have_switches = 1;
    }

    uint8_t key_bits[EVDEV_KEY_BITS];
    uint8_t sw_bits[EVDEV_SW_BITS];
    int key_ok = 0;
    int sw_ok = 0;
    if (have_keys) {
        memset(key_bits, 0, sizeof(key_bits));
        key_ok = ioctl(dev->fd, EVIOCGKEY(sizeof(key_bits)), key_bits) >= 0;
    }
    if (have_switches) {
        memset(sw_bits, 0, sizeof(sw_bits));
        sw_ok = ioctl(dev->fd, EVIOCGSW(sizeof(sw_bits)), sw_bits) >= 0;
    }

    for (size_t i = 0; i < dev->control_count; ++i) {
        evdev_control_map *control = &dev->controls[i];
        switch (control->native_type) {
            case EV_KEY:
                if (key_ok) {
                    evdev_push_entry(
                        dev, control->id,
                        evdev_bit_set(
                            key_bits, sizeof(key_bits),
                            control->native_code) ? 1 : 0,
                        flags);
                }
                break;
            case EV_SW:
                if (sw_ok) {
                    evdev_push_entry(
                        dev, control->id,
                        evdev_bit_set(
                            sw_bits, sizeof(sw_bits),
                            control->native_code) ? 1 : 0,
                        flags);
                }
                break;
            case EV_ABS: {
                if (control->kind == TACT_CONTROL_KIND_HAT) break;
                struct input_absinfo info;
                memset(&info, 0, sizeof(info));
                if (ioctl(dev->fd, EVIOCGABS(control->native_code),
                          &info) >= 0) {
                    int32_t value = 0;
                    if (evdev_abs_to_value(control, info.value, &value)) {
                        evdev_push_entry(dev, control->id, value, flags);
                    }
                }
                break;
            }
            default:
                break;
        }
    }

    for (unsigned h = 0; h < EVDEV_MAX_HATS; ++h) {
        if (dev->hat_control_id[h] == 0) continue;
        int got = 0;
        if (dev->hat_has_x[h]) {
            struct input_absinfo info;
            memset(&info, 0, sizeof(info));
            if (ioctl(dev->fd, EVIOCGABS(ABS_HAT0X + (int)(2u * h)),
                      &info) >= 0) {
                dev->hat_raw_x[h] = info.value;
                got = 1;
            }
        }
        if (dev->hat_has_y[h]) {
            struct input_absinfo info;
            memset(&info, 0, sizeof(info));
            if (ioctl(dev->fd, EVIOCGABS(ABS_HAT0Y + (int)(2u * h)),
                      &info) >= 0) {
                dev->hat_raw_y[h] = info.value;
                got = 1;
            }
        }
        if (got) {
            evdev_push_entry(
                dev, dev->hat_control_id[h],
                evdev_hat_value(dev->hat_raw_x[h], dev->hat_raw_y[h]), flags);
        }
    }

    const size_t count = dev->pending_count;
    if (count > 0) {
        const tactus_submit_time time = evdev_make_receipt_time();
        tactus_core_submit_frame_timed(
            core, dev->token, &time, 0, dev->pending, count);
    }
    evdev_clear_frame(dev);
    return 0;
}

static void evdev_handle_hat_event(
    evdev_device *dev, unsigned hat, int is_y, int32_t value) {
    if (hat >= EVDEV_MAX_HATS || dev->hat_control_id[hat] == 0) return;
    if (is_y) {
        dev->hat_raw_y[hat] = value;
    } else {
        dev->hat_raw_x[hat] = value;
    }
    evdev_queue_hat(dev, hat);
}

static int32_t evdev_mt_normalize(
    int32_t raw, const struct input_absinfo *info, int bipolar) {
    if (!info || info->maximum <= info->minimum) return 0;
    int32_t value = 0;
    const int32_t lo = bipolar ? -TACT_AXIS_FULL_SCALE : 0;
    if (!tactus_normalize_axis(
            raw, info->minimum, info->maximum,
            lo, TACT_AXIS_FULL_SCALE, &value)) {
        return 0;
    }
    return value;
}

static tact_contact_tool evdev_mt_tool(int32_t tool_code) {
    switch (tool_code) {
        case MT_TOOL_FINGER: return TACT_CONTACT_TOOL_FINGER;
        case MT_TOOL_PEN: return TACT_CONTACT_TOOL_PEN;
        case MT_TOOL_PALM: return TACT_CONTACT_TOOL_PALM;
        default: return TACT_CONTACT_TOOL_FINGER;
    }
}

static tact_contact_event evdev_mt_make_contact(
    const evdev_device *dev, const evdev_mt_slot *slot,
    tact_contact_phase phase) {
    tact_contact_event contact;
    memset(&contact, 0, sizeof(contact));
    contact.contact_id = slot->tracking_id >= 0
        ? (uint32_t)slot->tracking_id
        : (uint32_t)(slot - dev->mt_slots) + 1u;
    contact.phase = phase;
    contact.tool = evdev_mt_tool(slot->tool_code);
    if (dev->mt_has_x) {
        contact.x = evdev_mt_normalize(slot->x_raw, &dev->mt_x_info, 0);
    }
    if (dev->mt_has_y) {
        contact.y = evdev_mt_normalize(slot->y_raw, &dev->mt_y_info, 0);
    }
    contact.pressure = dev->mt_has_pressure
        ? evdev_mt_normalize(slot->pressure_raw, &dev->mt_pressure_info, 0)
        : TACT_AXIS_FULL_SCALE;
    if (dev->mt_has_tilt_x) {
        contact.tilt_x = evdev_mt_normalize(
            slot->tilt_x_raw, &dev->mt_tilt_x_info, 1);
    }
    if (dev->mt_has_tilt_y) {
        contact.tilt_y = evdev_mt_normalize(
            slot->tilt_y_raw, &dev->mt_tilt_y_info, 1);
    }
    return contact;
}

static void evdev_mt_flush_contacts(
    tact *core, evdev_device *dev, const tactus_submit_time *time) {
    if (!dev->has_mt || !dev->token) return;
    for (uint32_t i = 0; i < dev->max_contacts; ++i) {
        evdev_mt_slot *slot = &dev->mt_slots[i];
        if (slot->pending_phase == 0) continue;
        const tact_contact_event contact =
            evdev_mt_make_contact(dev, slot, (tact_contact_phase)slot->pending_phase);
        tactus_core_submit_contact_timed(
            core, dev->token, time, 0, &contact);
        slot->pending_phase = 0;
        if (contact.phase == TACT_CONTACT_PHASE_END ||
            contact.phase == TACT_CONTACT_PHASE_CANCEL) {
            slot->active = 0;
            slot->ending = 0;
            slot->tracking_id = -1;
        }
    }
}

static void evdev_mt_update_slot(
    evdev_device *dev, evdev_mt_slot *slot, tact_contact_phase phase) {
    (void)dev;
    if (slot->pending_phase == 0) {
        slot->pending_phase = phase;
    } else if (slot->pending_phase != TACT_CONTACT_PHASE_BEGIN &&
               slot->pending_phase != TACT_CONTACT_PHASE_END) {
        slot->pending_phase = phase;
    }
}

static void evdev_mt_reset_slot(evdev_mt_slot *slot) {
    slot->x_raw = 0;
    slot->y_raw = 0;
    slot->pressure_raw = 0;
    slot->tilt_x_raw = 0;
    slot->tilt_y_raw = 0;
    slot->tool_code = MT_TOOL_FINGER;
}

static void evdev_mt_event(
    evdev_device *dev, unsigned code, int32_t value) {
    if (!dev->has_mt) return;
    if (code == ABS_MT_SLOT) {
        if (value >= 0 && (uint32_t)value < dev->max_contacts) {
            dev->mt_current_slot = (uint32_t)value;
        }
        return;
    }
    const uint32_t index = dev->mt_current_slot;
    if (index >= dev->max_contacts) return;
    evdev_mt_slot *slot = &dev->mt_slots[index];
    switch (code) {
        case ABS_MT_TRACKING_ID:
            if (value >= 0) {
                if (slot->active && slot->tracking_id == value) {
                    evdev_mt_update_slot(
                        dev, slot, TACT_CONTACT_PHASE_UPDATE);
                } else if (slot->active) {
                    /* Replace an orphaned tracking id cleanly. */
                    slot->pending_phase = TACT_CONTACT_PHASE_END;
                    slot->ending = 1;
                } else {
                    evdev_mt_reset_slot(slot);
                    slot->active = 1;
                    slot->ending = 0;
                    slot->tracking_id = value;
                    slot->pending_phase = TACT_CONTACT_PHASE_BEGIN;
                }
            } else if (slot->active) {
                slot->pending_phase = TACT_CONTACT_PHASE_END;
                slot->ending = 1;
            }
            break;
        case ABS_MT_POSITION_X:
            slot->x_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_MT_POSITION_Y:
            slot->y_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_MT_PRESSURE:
            slot->pressure_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_MT_TOOL_TYPE:
            slot->tool_code = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_TILT_X:
            slot->tilt_x_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_TILT_Y:
            slot->tilt_y_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        default:
            break;
    }
}

static int evdev_add_output(
    evdev_device *dev, const tactus_output_desc *desc,
    uint32_t native_type, uint32_t native_code) {
    if (dev->output_count == dev->output_capacity) {
        size_t next = dev->output_capacity ? dev->output_capacity * 2u : 8u;
        evdev_output_map *grown = (evdev_output_map *)realloc(
            dev->outputs, next * sizeof(*grown));
        if (!grown) return -1;
        dev->outputs = grown;
        dev->output_capacity = next;
    }
    evdev_output_map *map = &dev->outputs[dev->output_count];
    map->id = (uint32_t)dev->output_count + 1u;
    map->kind = desc->kind;
    map->native_type = native_type;
    map->native_code = native_code;
    map->min_value = desc->min_value;
    map->max_value = desc->max_value;
    map->report_size = desc->report_size;
    dev->output_count++;
    return 0;
}

static void evdev_handle_event(
    tact *core, evdev_device *dev, const struct input_event *event) {
    if (dev->discard_until_syn) {
        if (event->type == EV_SYN && event->code == SYN_REPORT) {
            dev->discard_until_syn = 0;
            evdev_clear_frame(dev);
        }
        return;
    }

    switch (event->type) {
        case EV_SYN:
            if (event->code == SYN_DROPPED) {
                dev->discard_until_syn = 1;
                evdev_clear_frame(dev);
                if (dev->has_mt && dev->token) {
                    for (uint32_t i = 0; i < dev->max_contacts; ++i) {
                        evdev_mt_slot *slot = &dev->mt_slots[i];
                        if (!slot->active) continue;
                        tact_contact_event contact = evdev_mt_make_contact(
                            dev, slot, TACT_CONTACT_PHASE_CANCEL);
                        const tactus_submit_time cancel_time =
                            evdev_make_receipt_time();
                        tactus_core_submit_contact_timed(
                            core, dev->token, &cancel_time, 0, &contact);
                        slot->active = 0;
                        slot->ending = 0;
                        slot->pending_phase = 0;
                        slot->tracking_id = -1;
                    }
                }
                evdev_submit_sync(core, dev, TACT_EVENT_FLAG_RESYNC);
            } else if (event->code == SYN_REPORT) {
                const tactus_submit_time report_time =
                    evdev_make_report_time(dev, event);
                evdev_mt_flush_contacts(core, dev, &report_time);
                evdev_submit_frame(core, dev, &report_time);
            }
            break;

        case EV_REL: {
            const uint32_t code = (uint32_t)event->code;
            uint32_t lookup = code;
            int32_t scale = 1;
            if (code == (uint32_t)REL_WHEEL) {
                if (dev->wheel_hi_res) break; /* hi-res event carries delta */
                scale = 120;
            } else if (code == (uint32_t)REL_HWHEEL) {
                if (dev->hwheel_hi_res) break;
                scale = 120;
            } else if (code == (uint32_t)REL_WHEEL_HI_RES) {
                if (!dev->wheel_hi_res) break;
                lookup = (uint32_t)REL_WHEEL_HI_RES;
            } else if (code == (uint32_t)REL_HWHEEL_HI_RES) {
                if (!dev->hwheel_hi_res) break;
                lookup = (uint32_t)REL_HWHEEL_HI_RES;
            }
            evdev_control_map *control =
                evdev_find_control(dev, EV_REL, lookup);
            if (control) {
                const int64_t delta =
                    (int64_t)event->value * (int64_t)scale;
                evdev_queue_relative(dev, control, delta);
            }
            break;
        }

        case EV_KEY: {
            if (event->value == 2) break; /* kernel auto-repeat: no event */
            evdev_control_map *control =
                evdev_find_control(dev, EV_KEY, (uint32_t)event->code);
            if (control) {
                evdev_queue_discrete(
                    dev, control, event->value != 0 ? 1 : 0);
            }
            break;
        }

        case EV_SW: {
            evdev_control_map *control =
                evdev_find_control(dev, EV_SW, (uint32_t)event->code);
            if (control) {
                evdev_queue_discrete(
                    dev, control, event->value != 0 ? 1 : 0);
            }
            break;
        }

        case EV_ABS: {
            const uint32_t code = (uint32_t)event->code;
            if (dev->has_mt &&
                (evdev_is_mt_abs(code) || code == ABS_TILT_X ||
                 code == ABS_TILT_Y)) {
                evdev_mt_event(dev, code, event->value);
                break;
            }
            unsigned hat = 0;
            int is_y = 0;
            if (evdev_hat_code(code, &hat, &is_y)) {
                evdev_handle_hat_event(dev, hat, is_y, event->value);
                break;
            }
            evdev_control_map *control =
                evdev_find_control(dev, EV_ABS, code);
            if (control) {
                int32_t value = 0;
                if (evdev_abs_to_value(control, event->value, &value)) {
                    evdev_queue_discrete(dev, control, value);
                }
            }
            break;
        }

        default:
            break;
    }
}

static int evdev_add_control(
    evdev_device *dev,
    tactus_control_desc **descs,
    size_t *count,
    size_t *capacity,
    const tactus_control_desc *src) {
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2u : 32u;
        if (next < *count + 1u || next > SIZE_MAX / sizeof(*dev->controls) ||
            next > SIZE_MAX / sizeof(**descs)) {
            return -1;
        }
        tactus_control_desc *new_desc = (tactus_control_desc *)malloc(
            next * sizeof(*new_desc));
        evdev_control_map *new_map = (evdev_control_map *)malloc(
            next * sizeof(*new_map));
        if (!new_desc || !new_map) {
            free(new_desc);
            free(new_map);
            return -1;
        }
        if (*count > 0) {
            memcpy(new_desc, *descs, *count * sizeof(*new_desc));
            memcpy(new_map, dev->controls, *count * sizeof(*new_map));
        }
        free(*descs);
        free(dev->controls);
        *descs = new_desc;
        dev->controls = new_map;
        dev->control_capacity = next;
        *capacity = next;
    }

    tactus_control_desc desc = *src;
    desc.flags &= ~(uint32_t)TACT_CONTROL_FLAG_VALUE_VALID;
    desc.name = NULL;
    desc.unit = NULL;
    if (src->name) {
        desc.name = strdup(src->name);
        if (!desc.name) return -1;
    }
    if (src->unit) {
        desc.unit = strdup(src->unit);
        if (!desc.unit) {
            free((char *)desc.name);
            return -1;
        }
    }

    const uint32_t id = (uint32_t)(*count) + 1u;
    (*descs)[*count] = desc;
    dev->controls[*count] = (evdev_control_map){
        .id = id,
        .native_type = src->native_type,
        .native_code = src->native_code,
        .kind = src->kind,
        .role = src->role,
        .logical_min = src->min_value,
        .logical_max = src->max_value,
        .range_min = src->min_value,
        .range_max = src->max_value,
        .frame_index = -1,
        .relative_total = 0,
    };
    (*count)++;
    dev->control_count = *count;
    return 0;
}

static void evdev_free_descs(tactus_control_desc *descs, size_t count) {
    if (!descs) return;
    for (size_t i = 0; i < count; ++i) {
        free((char *)descs[i].name);
        free((char *)descs[i].unit);
    }
    free(descs);
}

static int evdev_register_device(tact *core, evdev_device *dev) {
    uint8_t key_bits[EVDEV_KEY_BITS];
    uint8_t rel_bits[EVDEV_REL_BITS];
    uint8_t abs_bits[EVDEV_ABS_BITS];
    uint8_t sw_bits[EVDEV_SW_BITS];
    uint8_t key_state[EVDEV_KEY_BITS];
    uint8_t sw_state[EVDEV_SW_BITS];
    memset(key_bits, 0, sizeof(key_bits));
    memset(rel_bits, 0, sizeof(rel_bits));
    memset(abs_bits, 0, sizeof(abs_bits));
    memset(sw_bits, 0, sizeof(sw_bits));
    memset(key_state, 0, sizeof(key_state));
    memset(sw_state, 0, sizeof(sw_state));

    int queried = 0;
    if (ioctl(dev->fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) >= 0) {
        queried = 1;
    }
    if (ioctl(dev->fd, EVIOCGBIT(EV_REL, sizeof(rel_bits)), rel_bits) >= 0) {
        queried = 1;
    }
    if (ioctl(dev->fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) >= 0) {
        queried = 1;
    }
    if (ioctl(dev->fd, EVIOCGBIT(EV_SW, sizeof(sw_bits)), sw_bits) >= 0) {
        queried = 1;
    }
    if (!queried) return -1;
    if (!evdev_any_bits(key_bits, sizeof(key_bits)) &&
        !evdev_any_bits(rel_bits, sizeof(rel_bits)) &&
        !evdev_any_bits(abs_bits, sizeof(abs_bits)) &&
        !evdev_any_bits(sw_bits, sizeof(sw_bits))) {
        return -1;
    }

    const int key_state_ok =
        ioctl(dev->fd, EVIOCGKEY(sizeof(key_state)), key_state) >= 0;
    const int sw_state_ok =
        ioctl(dev->fd, EVIOCGSW(sizeof(sw_state)), sw_state) >= 0;

    dev->wheel_hi_res =
        evdev_bit_set(rel_bits, sizeof(rel_bits), REL_WHEEL_HI_RES);
    dev->hwheel_hi_res =
        evdev_bit_set(rel_bits, sizeof(rel_bits), REL_HWHEEL_HI_RES);

    int has_gamepad = 0;
    int has_joystick = 0;
    int has_tablet = 0;
    int has_pointer = 0;
    int has_keyboard = 0;
    int has_media = 0;
    int has_abs = 0;
    int has_switches = 0;

    {
        const int has_mt_x =
            evdev_bit_set(abs_bits, sizeof(abs_bits), ABS_MT_POSITION_X);
        const int has_mt_y =
            evdev_bit_set(abs_bits, sizeof(abs_bits), ABS_MT_POSITION_Y);
        const int has_mt_slot =
            evdev_bit_set(abs_bits, sizeof(abs_bits), ABS_MT_SLOT);
        dev->mt_has_tracking = evdev_bit_set(
            abs_bits, sizeof(abs_bits), ABS_MT_TRACKING_ID);
        if (has_mt_x || has_mt_y || has_mt_slot ||
            dev->mt_has_tracking) {
            dev->has_mt = 1;
            dev->mt_has_x = has_mt_x;
            dev->mt_has_y = has_mt_y;
            if (has_mt_x) {
                memset(&dev->mt_x_info, 0, sizeof(dev->mt_x_info));
                (void)ioctl(dev->fd, EVIOCGABS(ABS_MT_POSITION_X),
                            &dev->mt_x_info);
            }
            if (has_mt_y) {
                memset(&dev->mt_y_info, 0, sizeof(dev->mt_y_info));
                (void)ioctl(dev->fd, EVIOCGABS(ABS_MT_POSITION_Y),
                            &dev->mt_y_info);
            }
            dev->mt_has_pressure = evdev_bit_set(
                abs_bits, sizeof(abs_bits), ABS_MT_PRESSURE);
            if (dev->mt_has_pressure) {
                memset(&dev->mt_pressure_info, 0,
                       sizeof(dev->mt_pressure_info));
                (void)ioctl(dev->fd, EVIOCGABS(ABS_MT_PRESSURE),
                            &dev->mt_pressure_info);
            }
            dev->mt_has_tilt_x =
                evdev_bit_set(abs_bits, sizeof(abs_bits), ABS_TILT_X);
            dev->mt_has_tilt_y =
                evdev_bit_set(abs_bits, sizeof(abs_bits), ABS_TILT_Y);
            if (dev->mt_has_tilt_x) {
                memset(&dev->mt_tilt_x_info, 0,
                       sizeof(dev->mt_tilt_x_info));
                (void)ioctl(dev->fd, EVIOCGABS(ABS_TILT_X),
                            &dev->mt_tilt_x_info);
            }
            if (dev->mt_has_tilt_y) {
                memset(&dev->mt_tilt_y_info, 0,
                       sizeof(dev->mt_tilt_y_info));
                (void)ioctl(dev->fd, EVIOCGABS(ABS_TILT_Y),
                            &dev->mt_tilt_y_info);
            }
            uint32_t contacts = 0;
            if (has_mt_slot) {
                struct input_absinfo slot_info;
                memset(&slot_info, 0, sizeof(slot_info));
                if (ioctl(dev->fd, EVIOCGABS(ABS_MT_SLOT), &slot_info) >= 0
                    && slot_info.maximum >= slot_info.minimum) {
                    contacts = (uint32_t)(slot_info.maximum -
                        slot_info.minimum) + 1u;
                }
            }
            if (contacts == 0) contacts = 10u;
            if (contacts > TACTUS_MAX_CONTACTS) {
                contacts = TACTUS_MAX_CONTACTS;
            }
            dev->max_contacts = contacts;
            for (uint32_t i = 0; i < TACTUS_MAX_CONTACTS; ++i) {
                dev->mt_slots[i].tracking_id = -1;
                evdev_mt_reset_slot(&dev->mt_slots[i]);
            }
            has_tablet = 1;
        }
    }

    for (unsigned code = 0; code <= KEY_MAX; ++code) {
        if (!evdev_bit_set(key_bits, sizeof(key_bits), code)) continue;
        if ((code >= BTN_GAMEPAD && code <= BTN_THUMBR) ||
            (code >= BTN_DPAD_UP && code <= BTN_DPAD_RIGHT) ||
            code == BTN_START || code == BTN_SELECT) {
            has_gamepad = 1;
        }
        if (code >= BTN_JOYSTICK && code <= BTN_DEAD) has_joystick = 1;
        if (code >= BTN_MOUSE && code <= BTN_TASK) has_pointer = 1;
        if (code >= BTN_DIGI && code < BTN_WHEEL) has_tablet = 1;
    }
    for (unsigned code = 0; code <= REL_MAX; ++code) {
        if (!evdev_bit_set(rel_bits, sizeof(rel_bits), code)) continue;
        if (code == REL_X || code == REL_Y) has_pointer = 1;
    }
    for (unsigned code = 0; code <= ABS_MAX; ++code) {
        if (!evdev_bit_set(abs_bits, sizeof(abs_bits), code)) continue;
        if (evdev_is_mt_abs(code)) has_tablet = 1;
    }

    tactus_control_desc *descs = NULL;
    size_t count = 0;
    size_t capacity = 0;

    /* EV_KEY: keyboard, media, pointer, gamepad/joystick, generic buttons. */
    for (unsigned code = 0; code <= KEY_MAX; ++code) {
        if (!evdev_bit_set(key_bits, sizeof(key_bits), code)) continue;
        if (evdev_skip_key(code)) continue;

        tact_control_role role = TACT_ROLE_NONE;
        uint32_t usage_page = 0;
        uint32_t usage = 0;
        const enum evdev_key_category category = evdev_key_kind(
            code, &role, &usage_page, &usage);
        if (category == EVDEV_KEY_CATEGORY_NONE) continue;

        const char *name;
        switch (category) {
            case EVDEV_KEY_CATEGORY_KEYBOARD:
                name = role == TACT_ROLE_NONE ? "Key" : "Keyboard Key";
                has_keyboard = 1;
                break;
            case EVDEV_KEY_CATEGORY_MEDIA:
                name = "Media Key";
                has_media = 1;
                break;
            case EVDEV_KEY_CATEGORY_POINTER_BUTTON:
                name = "Pointer Button";
                has_pointer = 1;
                break;
            case EVDEV_KEY_CATEGORY_GAMEPAD_BUTTON:
                name = "Gamepad Button";
                has_gamepad = 1;
                break;
            case EVDEV_KEY_CATEGORY_JOYSTICK_BUTTON:
                name = "Joystick Button";
                has_joystick = 1;
                break;
            case EVDEV_KEY_CATEGORY_TABLET_BUTTON:
                name = "Tablet Button";
                has_tablet = 1;
                break;
            case EVDEV_KEY_CATEGORY_OTHER:
                name = "Button";
                break;
            default:
                name = "Button";
                break;
        }

        char dynamic_name[48];
        if (role == TACT_ROLE_NONE) {
            snprintf(dynamic_name, sizeof(dynamic_name),
                     "%s 0x%X", name, code);
            name = dynamic_name;
        }
        const int initial =
            key_state_ok
                ? (evdev_bit_set(
                       key_state, sizeof(key_state), code) ? 1 : 0)
                : 0;
        if (evdev_add_control(
                dev, &descs, &count, &capacity,
                &(tactus_control_desc){
                    .kind = TACT_CONTROL_KIND_BUTTON,
                    .role = role,
                    .usage_page = usage_page,
                    .usage = usage,
                    .native_type = EV_KEY,
                    .native_code = code,
                    .min_value = 0,
                    .max_value = 1,
                    .neutral_value = 0,
                    .initial_value = initial,
                    .initial_valid = key_state_ok,
                    .name = name,
                }) != 0) {
            goto fail;
        }
    }

    /* EV_REL: pointer motion, wheels in v120 units, generic relative axes. */
    for (unsigned code = 0; code <= REL_MAX; ++code) {
        if (!evdev_bit_set(rel_bits, sizeof(rel_bits), code)) continue;
        if (code == REL_WHEEL && dev->wheel_hi_res) continue;
        if (code == REL_HWHEEL && dev->hwheel_hi_res) continue;
        if (code == REL_WHEEL_HI_RES && !dev->wheel_hi_res) continue;
        if (code == REL_HWHEEL_HI_RES && !dev->hwheel_hi_res) continue;
#ifdef REL_RESERVED
        if (code == REL_RESERVED) continue;
#endif

        tact_control_role role = TACT_ROLE_NONE;
        const char *name = "Relative Axis";
        const char *unit = "count";
        uint32_t usage = 0;
        switch (code) {
            case REL_X:
                role = TACT_ROLE_POINTER_X;
                name = "Pointer X";
                usage = 0x30;
                has_pointer = 1;
                break;
            case REL_Y:
                role = TACT_ROLE_POINTER_Y;
                name = "Pointer Y";
                usage = 0x31;
                has_pointer = 1;
                break;
            case REL_WHEEL:
            case REL_WHEEL_HI_RES:
                role = TACT_ROLE_WHEEL_Y;
                name = "Wheel Y";
                unit = "120 per detent";
                usage = 0x38;
                has_pointer = 1;
                break;
            case REL_HWHEEL:
            case REL_HWHEEL_HI_RES:
                role = TACT_ROLE_WHEEL_X;
                name = "Wheel X";
                unit = "120 per detent";
                usage = 0;
                has_pointer = 1;
                break;
            case REL_DIAL:
                name = "Relative Dial";
                break;
            case REL_Z:
                name = "Relative Z";
                break;
            case REL_RX:
                name = "Relative RX";
                usage = 0x33;
                break;
            case REL_RY:
                name = "Relative RY";
                usage = 0x34;
                break;
            case REL_RZ:
                name = "Relative RZ";
                usage = 0x35;
                break;
            case REL_MISC:
                name = "Relative Misc";
                break;
            default:
                break;
        }
        char dynamic_name[48];
        if (role == TACT_ROLE_NONE && code != REL_DIAL &&
            code != REL_Z && code != REL_RX && code != REL_RY &&
            code != REL_RZ && code != REL_MISC) {
            snprintf(dynamic_name, sizeof(dynamic_name),
                     "Relative Axis 0x%X", code);
            name = dynamic_name;
        }
        if (evdev_add_control(
                dev, &descs, &count, &capacity,
                &(tactus_control_desc){
                    .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                    .role = role,
                    .usage_page = 0x01,
                    .usage = usage,
                    .native_type = EV_REL,
                    .native_code = code,
                    .min_value = INT32_MIN,
                    .max_value = INT32_MAX,
                    .neutral_value = 0,
                    .initial_value = 0,
                    .initial_valid = 0,
                    .name = name,
                    .unit = unit,
                }) != 0) {
            goto fail;
        }
    }

    /* EV_ABS hats: pair X/Y raw axes into one 9-state hat control. */
    for (unsigned h = 0; h < EVDEV_MAX_HATS; ++h) {
        const unsigned xcode = (unsigned)ABS_HAT0X + 2u * h;
        const unsigned ycode = (unsigned)ABS_HAT0Y + 2u * h;
        const int has_x = evdev_bit_set(abs_bits, sizeof(abs_bits), xcode);
        const int has_y = evdev_bit_set(abs_bits, sizeof(abs_bits), ycode);
        if (!has_x && !has_y) continue;
        dev->hat_has_x[h] = has_x;
        dev->hat_has_y[h] = has_y;

        int valid = 0;
        if (has_x) {
            struct input_absinfo info;
            memset(&info, 0, sizeof(info));
            if (ioctl(dev->fd, EVIOCGABS(xcode), &info) >= 0) {
                dev->hat_raw_x[h] = info.value;
                valid = 1;
            }
        }
        if (has_y) {
            struct input_absinfo info;
            memset(&info, 0, sizeof(info));
            if (ioctl(dev->fd, EVIOCGABS(ycode), &info) >= 0) {
                dev->hat_raw_y[h] = info.value;
                valid = 1;
            }
        }
        const uint32_t control_id = (uint32_t)count + 1u;
        char hat_name[32];
        snprintf(hat_name, sizeof(hat_name), "Hat %u", h);
        if (evdev_add_control(
                dev, &descs, &count, &capacity,
                &(tactus_control_desc){
                    .kind = TACT_CONTROL_KIND_HAT,
                    .role = TACT_ROLE_NONE,
                    .usage_page = 0x01,
                    .usage = 0x39,
                    .native_type = EV_ABS,
                    .native_code = has_x ? xcode : ycode,
                    .min_value = 0,
                    .max_value = 8,
                    .neutral_value = 0,
                    .initial_value = evdev_hat_value(
                        dev->hat_raw_x[h], dev->hat_raw_y[h]),
                    .initial_valid = valid,
                    .name = hat_name,
                }) != 0) {
            goto fail;
        }
        dev->hat_control_id[h] = control_id;
        has_abs = 1;
    }

    /* EV_ABS non-multitouch axes: normalize absolute logical ranges. */
    for (unsigned code = 0; code <= ABS_MAX; ++code) {
        if (!evdev_bit_set(abs_bits, sizeof(abs_bits), code)) continue;
        if (evdev_is_mt_abs(code)) continue;
        if (dev->has_mt && (code == ABS_TILT_X || code == ABS_TILT_Y)) {
            continue;
        }
        if (code >= ABS_HAT0X && code <= ABS_HAT3Y) continue;

        struct input_absinfo info;
        memset(&info, 0, sizeof(info));
        if (ioctl(dev->fd, EVIOCGABS(code), &info) < 0) continue;
        if (info.maximum <= info.minimum) continue; /* invalid range */

        const int bipolar = info.minimum < 0 && info.maximum > 0;
        const int32_t target_min =
            bipolar ? -TACT_AXIS_FULL_SCALE : 0;
        const int32_t target_max = TACT_AXIS_FULL_SCALE;
        const tact_control_role role =
            evdev_abs_role(code, has_gamepad, has_joystick && !has_gamepad);
        int32_t initial = 0;
        if (!tactus_normalize_axis(
                info.value, info.minimum, info.maximum,
                target_min, target_max, &initial)) {
            continue;
        }

        char axis_name[48];
        const char *name = axis_name;
        if (role >= TACT_ROLE_GAMEPAD_SOUTH &&
            role <= TACT_ROLE_GAMEPAD_HOME) {
            name = "Gamepad Axis";
        } else if (role >= TACT_ROLE_JOYSTICK_X &&
                   role <= TACT_ROLE_JOYSTICK_WHEEL) {
            name = "Joystick Axis";
        } else {
            snprintf(axis_name, sizeof(axis_name), "Absolute Axis 0x%X", code);
        }

        const uint32_t control_id = (uint32_t)count + 1u;
        if (evdev_add_control(
                dev, &descs, &count, &capacity,
                &(tactus_control_desc){
                    .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                    .flags = bipolar
                        ? (uint32_t)TACT_CONTROL_FLAG_BIPOLAR
                        : 0u,
                    .role = role,
                    .usage_page = 0x01,
                    .usage = evdev_abs_hid_usage(code),
                    .native_type = EV_ABS,
                    .native_code = code,
                    .min_value = target_min,
                    .max_value = target_max,
                    .neutral_value = 0,
                    .initial_value = initial,
                    .initial_valid = 1,
                    .name = name,
                    .unit = "normalized",
                }) != 0) {
            goto fail;
        }
        /* The map stores target bounds in min/max_value; patch the source
         * logical range on the freshly appended entry. */
        evdev_control_map *map = &dev->controls[control_id - 1u];
        map->logical_min = info.minimum;
        map->logical_max = info.maximum;
        map->range_min = target_min;
        map->range_max = target_max;
        has_abs = 1;
    }

    /* EV_SW: persistent switches, never synthetically neutralized. */
    for (unsigned code = 0; code <= SW_MAX; ++code) {
        if (!evdev_bit_set(sw_bits, sizeof(sw_bits), code)) continue;
        tact_control_role role = TACT_ROLE_NONE;
        const char *name = "Switch";
        switch (code) {
            case SW_LID:
                role = TACT_ROLE_SWITCH_LID;
                name = "Lid Switch";
                break;
            case SW_TABLET_MODE:
                role = TACT_ROLE_SWITCH_TABLET_MODE;
                name = "Tablet Mode Switch";
                break;
            default:
                break;
        }
        char dynamic_name[48];
        if (role == TACT_ROLE_NONE) {
            snprintf(dynamic_name, sizeof(dynamic_name), "Switch 0x%X", code);
            name = dynamic_name;
        }
        const int initial =
            sw_state_ok
                ? (evdev_bit_set(sw_state, sizeof(sw_state), code) ? 1 : 0)
                : 0;
        if (evdev_add_control(
                dev, &descs, &count, &capacity,
                &(tactus_control_desc){
                    .kind = TACT_CONTROL_KIND_SWITCH,
                    .role = role,
                    .usage_page = 0x01,
                    .usage = 0,
                    .native_type = EV_SW,
                    .native_code = code,
                    .min_value = 0,
                    .max_value = 1,
                    .neutral_value = 0,
                    .initial_value = initial,
                    .initial_valid = sw_state_ok,
                    .name = name,
                }) != 0) {
            goto fail;
        }
        has_switches = 1;
    }

    uint32_t class_flags = 0;
    if (has_keyboard) class_flags |= TACT_DEVICE_CLASS_KEYBOARD;
    if (has_pointer) class_flags |= TACT_DEVICE_CLASS_POINTER;
    if (has_gamepad) class_flags |= TACT_DEVICE_CLASS_GAMEPAD;
    if (has_joystick) class_flags |= TACT_DEVICE_CLASS_JOYSTICK;
    if (has_tablet) class_flags |= TACT_DEVICE_CLASS_TABLET;
    if (has_media) class_flags |= TACT_DEVICE_CLASS_MEDIA;
    if (has_switches) class_flags |= TACT_DEVICE_CLASS_SWITCH;
    if (has_abs && !has_gamepad && !has_joystick && !has_tablet &&
        !has_pointer) {
        class_flags |= TACT_DEVICE_CLASS_MULTI_AXIS;
    }
    if (class_flags == 0) class_flags = TACT_DEVICE_CLASS_OTHER;

    char name[256];
    memset(name, 0, sizeof(name));
    if (ioctl(dev->fd, EVIOCGNAME(sizeof(name) - 1), name) < 0 ||
        name[0] == '\0') {
        snprintf(name, sizeof(name), "evdev %s", dev->path);
    }
    name[sizeof(name) - 1] = '\0';
    struct input_id ids;
    memset(&ids, 0, sizeof(ids));
    (void)ioctl(dev->fd, EVIOCGID, &ids);

    tactus_output_desc out_descs[24];
    char out_names[24][40];
    size_t out_count = 0;
    memset(out_descs, 0, sizeof(out_descs));
    dev->output_count = 0;
    dev->ff_uploaded = 0;
    dev->ff_effect_id = -1;

    uint8_t led_bits[EVDEV_LED_BITS];
    memset(led_bits, 0, sizeof(led_bits));
    if (ioctl(dev->fd, EVIOCGBIT(EV_LED, sizeof(led_bits)), led_bits) >= 0) {
        for (unsigned code = 0; code <= LED_MAX && out_count < 24; ++code) {
            if (!evdev_bit_set(led_bits, sizeof(led_bits), code)) continue;
            const char *led_name = "LED";
            switch (code) {
                case LED_NUML: led_name = "Num Lock LED"; break;
                case LED_CAPSL: led_name = "Caps Lock LED"; break;
                case LED_SCROLLL: led_name = "Scroll Lock LED"; break;
#ifdef LED_COMPOSE
                case LED_COMPOSE: led_name = "Compose LED"; break;
#endif
#ifdef LED_KANA
                case LED_KANA: led_name = "Kana LED"; break;
#endif
#ifdef LED_SLEEP
                case LED_SLEEP: led_name = "Sleep LED"; break;
#endif
#ifdef LED_SUSPEND
                case LED_SUSPEND: led_name = "Suspend LED"; break;
#endif
#ifdef LED_MUTE
                case LED_MUTE: led_name = "Mute LED"; break;
#endif
#ifdef LED_MISC
                case LED_MISC: led_name = "Misc LED"; break;
#endif
#ifdef LED_MAIL
                case LED_MAIL: led_name = "Mail LED"; break;
#endif
#ifdef LED_CHARGING
                case LED_CHARGING: led_name = "Charging LED"; break;
#endif
                default: break;
            }
            snprintf(out_names[out_count], sizeof(out_names[out_count]),
                     "%s", led_name);
            out_descs[out_count] = (tactus_output_desc){
                .kind = TACT_OUTPUT_KIND_LED,
                .usage_page = 0x08,
                .usage = code + 1u,
                .native_type = EV_LED,
                .native_code = code,
                .min_value = 0,
                .max_value = 1,
                .name = out_names[out_count],
            };
            if (evdev_add_output(dev, &out_descs[out_count],
                                 EV_LED, code) != 0) {
                goto fail;
            }
            out_count++;
        }
    }

    uint8_t ff_bits[EVDEV_FF_BITS];
    memset(ff_bits, 0, sizeof(ff_bits));
    if (out_count < 24 &&
        ioctl(dev->fd, EVIOCGBIT(EV_FF, sizeof(ff_bits)), ff_bits) >= 0 &&
        evdev_bit_set(ff_bits, sizeof(ff_bits), FF_RUMBLE)) {
        snprintf(out_names[out_count], sizeof(out_names[out_count]),
                 "Rumble");
        out_descs[out_count] = (tactus_output_desc){
            .kind = TACT_OUTPUT_KIND_RUMBLE,
            .usage_page = 0x09,
            .usage = 0,
            .native_type = EV_FF,
            .native_code = FF_RUMBLE,
            .min_value = 0,
            .max_value = 65535,
            .name = out_names[out_count],
        };
        if (evdev_add_output(dev, &out_descs[out_count],
                             EV_FF, FF_RUMBLE) != 0) {
            goto fail;
        }
        out_count++;
    }

    const tactus_device_desc desc = {
        .class_flags = class_flags,
        .vendor_id = (uint32_t)ids.vendor,
        .product_id = (uint32_t)ids.product,
        .bus = (uint32_t)ids.bustype,
        .name = name,
        .controls = descs,
        .control_count = (uint32_t)count,
        .max_contacts = dev->has_mt ? dev->max_contacts : 0,
        .outputs = out_count ? out_descs : NULL,
        .output_count = (uint32_t)out_count,
    };
    dev->token = tactus_core_register_device(core, &desc);
    evdev_free_descs(descs, count);
    if (!dev->token) {
        free(dev->controls);
        dev->controls = NULL;
        dev->control_count = 0;
        dev->control_capacity = 0;
        free(dev->outputs);
        dev->outputs = NULL;
        dev->output_count = 0;
        dev->output_capacity = 0;
        return -1;
    }
    evdev_clear_frame(dev);
    return 0;

fail:
    evdev_free_descs(descs, count);
    free(dev->controls);
    dev->controls = NULL;
    dev->control_count = 0;
    dev->control_capacity = 0;
    free(dev->outputs);
    dev->outputs = NULL;
    dev->output_count = 0;
    dev->output_capacity = 0;
    return -1;
}

static int evdev_open_device(tact *core, const char *path, evdev_device *out) {
    int writable = 1;
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        writable = 0;
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    }
    if (fd < 0) return -1;

    struct stat node;
    if (fstat(fd, &node) != 0) {
        close(fd);
        return -1;
    }

    memset(out, 0, sizeof(*out));
    out->fd = fd;
    out->writable = writable;
    out->node_dev = node.st_dev;
    out->node_ino = node.st_ino;
    out->node_rdev = node.st_rdev;
    snprintf(out->path, sizeof(out->path), "%s", path);
    int clockid = CLOCK_MONOTONIC;
    if (ioctl(fd, EVIOCSCLOCKID, &clockid) == 0) {
        out->clock_monotonic = 1;
    } else {
        out->clock_monotonic = 0;
        char note[160];
        snprintf(note, sizeof(note),
                 "evdev %s: EVIOCSCLOCKID CLOCK_MONOTONIC failed: %s; "
                 "using receipt timestamps", path, strerror(errno));
        tactus_core_append_diagnostic(core, note);
    }
    if (evdev_register_device(core, out) != 0) {
        evdev_free_device(out);
        return -1;
    }
    return 0;
}

static int evdev_has_path(const evdev_state *st, const char *path) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (strcmp(st->devices[i].path, path) == 0) return 1;
    }
    return 0;
}

static int evdev_same_node(const evdev_device *dev, const char *path) {
    struct stat node;
    if (stat(path, &node) != 0) return 0;
    return dev->node_dev == node.st_dev &&
        dev->node_ino == node.st_ino &&
        dev->node_rdev == node.st_rdev;
}

static int evdev_reserve_device(evdev_state *st, size_t needed) {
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

static void evdev_remove_at(tact *core, evdev_state *st, size_t index) {
    if (index >= st->device_count) return;
    if (st->devices[index].token) {
        tactus_core_unregister_device(core, st->devices[index].token);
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

static void evdev_remove_missing(tact *core, evdev_state *st) {
    for (size_t i = st->device_count; i > 0; --i) {
        const size_t index = i - 1u;
        if (!evdev_same_node(&st->devices[index], st->devices[index].path)) {
            evdev_remove_at(core, st, index);
        }
    }
}

static DIR *evdev_open_input_dir(void) {
    return opendir(EVDEV_INPUT_DIR);
}

static void evdev_scan_dir(tact *core, evdev_state *st, DIR *dir) {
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
        if (evdev_open_device(core, path, &dev) != 0) continue;
        st->devices[st->device_count++] = dev;
    }
}

static void evdev_rescan(tact *core, evdev_state *st) {
    evdev_remove_missing(core, st);
    DIR *dir = evdev_open_input_dir();
    if (!dir) return;
    evdev_scan_dir(core, st, dir);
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

static void evdev_free_state(evdev_state *st) {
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
    if (st->wake_pipe[0] >= 0) close(st->wake_pipe[0]);
    if (st->wake_pipe[1] >= 0) close(st->wake_pipe[1]);
    free(st);
}

static int evdev_setup_wake_pipe(evdev_state *st) {
    if (pipe(st->wake_pipe) != 0) return -1;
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
    return 0;
}

static int evdev_reserve_poll(evdev_state *st, size_t needed) {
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

static int evdev_start(tact *core, char *err, size_t err_cap) {
    tactus_core_set_timestamp_hint(core, TACT_TIMESTAMP_KERNEL, 1000);
    evdev_state *st = (evdev_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "evdev: state allocation failed");
        return -1;
    }
    st->wake_pipe[0] = -1;
    st->wake_pipe[1] = -1;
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

    evdev_scan_dir(core, st, dir);
    closedir(dir);

    core->backend = st;
    return 0;
}

static void evdev_stop(tact *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st) return;
    evdev_free_state(st);
    core->backend = NULL;
}

static void evdev_wake(tact *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st || st->wake_pipe[1] < 0) return;
    if (atomic_exchange_explicit(&st->wake_pending, 1, memory_order_acq_rel) != 0) {
        return;
    }
    const unsigned char byte = 1;
    while (write(st->wake_pipe[1], &byte, 1) < 0 && errno == EINTR) {}
}

static int evdev_drain_fd(int fd) {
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

static void evdev_flush(tact *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st) return;

    for (size_t i = st->device_count; i > 0; --i) {
        const size_t index = i - 1u;
        evdev_device *dev = &st->devices[index];
        evdev_clear_frame(dev);
        dev->discard_until_syn = 0;
        if (dev->fd >= 0 && evdev_drain_fd(dev->fd) != 0) {
            evdev_remove_at(core, st, index);
        }
    }
    evdev_drain_inotify(st);
    evdev_rescan(core, st);
}

static void evdev_sync_state(tact *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        evdev_submit_sync(
            core, &st->devices[i], TACT_EVENT_FLAG_RESYNC);
    }
}

static int evdev_read_device(tact *core, evdev_device *dev) {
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
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
        return -1;
    }
}

static void evdev_wait(tact *core) {
    evdev_state *st = (evdev_state *)core->backend;
    if (!st) return;

    for (;;) {
        if (tactus_internal_stopping(core)) return;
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

        const int rc = poll(st->pollfds, nfds, -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (rc == 0) continue;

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
                evdev_rescan(core, st);
                return;
            }
            if ((inotify_revents &
                 (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                evdev_drain_inotify(st);
                evdev_rescan(core, st);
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
                if (evdev_read_device(core, dev) != 0) dead = 1;
            }
            if ((revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) dead = 1;
            if (dead) evdev_remove_at(core, st, device_index);
        }

        if (processed) return;
    }
}

static evdev_device *evdev_find_by_device_id(
    evdev_state *st, uint32_t device_id) {
    if (!st || device_id == 0) return NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        evdev_device *dev = &st->devices[i];
        if (dev->token && tactus_core_device_id(dev->token) == device_id) return dev;
    }
    return NULL;
}

static int evdev_write_event(evdev_device *dev, uint16_t type,
                             uint16_t code, int32_t value) {
    if (!dev || dev->fd < 0 || !dev->writable) return -1;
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
        written = write(dev->fd, &ev, sizeof(ev));
    } while (written < 0 && errno == EINTR);
    if (written != (ssize_t)sizeof(ev)) return -1;
    do {
        written = write(dev->fd, &sync, sizeof(sync));
    } while (written < 0 && errno == EINTR);
    return written == (ssize_t)sizeof(sync) ? 0 : -1;
}

static int evdev_output_scalar(
    tact *core, uint32_t device_id, uint32_t output_id, int32_t value) {
    evdev_state *st = core ? (evdev_state *)core->backend : NULL;
    evdev_device *dev = evdev_find_by_device_id(st, device_id);
    if (!dev || output_id == 0 || output_id > dev->output_count) return -1;
    const evdev_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACT_OUTPUT_KIND_LED ||
        output->native_type != EV_LED) {
        return -1;
    }
    return evdev_write_event(
        dev, EV_LED, (uint16_t)output->native_code, value != 0 ? 1 : 0);
}

static int evdev_rumble(
    tact *core, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms) {
    evdev_state *st = core ? (evdev_state *)core->backend : NULL;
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
    if (duration_ms == 0 || (low <= 0 && high <= 0)) {
        if (!dev->ff_uploaded || dev->ff_effect_id < 0) return 0;
        if (evdev_write_event(dev, EV_FF,
                              (uint16_t)dev->ff_effect_id, 0) != 0) {
            return -1;
        }
        (void)ioctl(dev->fd, EVIOCRMFF, (int)dev->ff_effect_id);
        dev->ff_uploaded = 0;
        dev->ff_effect_id = -1;
        return 0;
    }
    struct ff_effect effect;
    memset(&effect, 0, sizeof(effect));
    effect.type = FF_RUMBLE;
    effect.id = dev->ff_uploaded ? dev->ff_effect_id : (int16_t)-1;
    effect.replay.length = (uint16_t)(duration_ms > 65535u
        ? 65535u : duration_ms);
    effect.replay.delay = 0;
    effect.u.rumble.strong_magnitude =
        (uint16_t)(low < 0 ? 0 : (low > 65535 ? 65535 : low));
    effect.u.rumble.weak_magnitude =
        (uint16_t)(high < 0 ? 0 : (high > 65535 ? 65535 : high));
    if (ioctl(dev->fd, EVIOCSFF, &effect) < 0) return -1;
    dev->ff_effect_id = effect.id;
    dev->ff_uploaded = 1;
    return evdev_write_event(dev, EV_FF, (uint16_t)effect.id, 1);
}

const tactus_backend_ops tactus_evdev_ops = {
    .name = "linux-evdev",
    .flags = TACT_CAP_HOTPLUG | TACT_CAP_STATE_QUERY |
        TACT_CAP_CONTACTS | TACT_CAP_OUTPUT,
    .start = evdev_start,
    .stop = evdev_stop,
    .wake = evdev_wake,
    .flush = evdev_flush,
    .sync_state = evdev_sync_state,
    .wait = evdev_wait,
    .output_scalar = evdev_output_scalar,
    .rumble = evdev_rumble,
};
