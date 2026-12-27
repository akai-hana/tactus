/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux/Wayland raw input backend via libinput and udev.
 *
 * Runs on the input thread. Devices and controls are exposed through generic
 * Tactus descriptors; keyboard codes map to physical roles without active
 * layout translation. Touch and tablet tools produce contact lifecycles,
 * touchpad swipe/pinch/hold gestures produce gesture events, and writable
 * evdev nodes located by libinput sysname provide keyboard LED and
 * force-feedback rumble outputs. Focus/capture gating and synthetic
 * neutralization belong to the core. Text/IME translation is not performed,
 * so TACT_CAP_TEXT is not offered.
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
#include <sys/ioctl.h>
#include <unistd.h>

#include <libinput.h>
#include <libudev.h>
#include <linux/input.h>

#include "tactus_linux_map.h"

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef FF_RUMBLE
#define FF_RUMBLE 0x50
#endif

#define WAYLAND_LED_BITS ((LED_MAX / 8u) + 2u)
#define WAYLAND_FF_BITS ((FF_MAX / 8u) + 2u)
#define WAYLAND_DEFAULT_TOUCH_COUNT 10u
#define WAYLAND_EVDEV_PATH_CAPACITY 256u
#define WAYLAND_TRANSFORM_SPAN 65535.0
/* libinput gesture deltas are normalized to a 1000 dpi device. */
#define WAYLAND_GESTURE_FALLBACK_COUNTS 4000.0
#define WAYLAND_GESTURE_COUNTS_PER_MM (1000.0 / 25.4)

/* Native identifiers for libinput controls that have no single evdev code. */
enum {
    WAYLAND_NATIVE_SCROLL_CONTINUOUS = 0x1001,
    WAYLAND_NATIVE_TABLET_AXIS = 0x1002,
    WAYLAND_NATIVE_TABLET_TOOL = 0x1003,
    WAYLAND_NATIVE_TABLET_PAD_BUTTON = 0x1004,
    WAYLAND_NATIVE_TABLET_PAD_RING = 0x1005,
    WAYLAND_NATIVE_TABLET_PAD_STRIP = 0x1006
};

enum {
    WAYLAND_SCROLL_CONT_X = 1,
    WAYLAND_SCROLL_CONT_Y = 2
};

enum {
    WAYLAND_TABLET_X = 1,
    WAYLAND_TABLET_Y = 2,
    WAYLAND_TABLET_PRESSURE = 3,
    WAYLAND_TABLET_DISTANCE = 4,
    WAYLAND_TABLET_TILT_X = 5,
    WAYLAND_TABLET_TILT_Y = 6,
    WAYLAND_TABLET_WHEEL = 7
};

typedef struct wayland_control_map {
    uint32_t id;
    uint32_t native_type;
    uint32_t native_code;
    tact_control_kind kind;
    tact_control_role role;
} wayland_control_map;

typedef struct wayland_output_map {
    uint32_t id;
    tact_output_kind kind;
    uint32_t native_type;
    uint32_t native_code;
} wayland_output_map;

typedef struct wayland_touch_contact {
    uint32_t id;
    int active;
    int32_t x;
    int32_t y;
} wayland_touch_contact;

typedef struct wayland_device {
    struct libinput_device *native;
    tactus_device_token *token;
    wayland_control_map *controls;
    size_t control_count;
    size_t control_capacity;
    wayland_output_map *outputs;
    size_t output_count;
    size_t output_capacity;
    uint32_t x_id;
    uint32_t y_id;
    uint32_t wheel_x_id;
    uint32_t wheel_y_id;
    double tablet_width;
    double tablet_height;
    double touch_width;
    double touch_height;
    double gesture_width;
    double gesture_height;
    uint32_t active_tool_id;
    int tool_contact_active;
    tact_contact_event tool_contact;
    wayland_touch_contact touch_contacts[TACTUS_MAX_CONTACTS];
    int evdev_fd;
    int evdev_writable;
    int ff_uploaded;
    int16_t ff_effect_id;
} wayland_device;

typedef struct wayland_state {
    struct libinput *libinput;
    struct udev *udev;
    wayland_device *devices;
    size_t device_count;
    size_t device_capacity;
    int wake_pipe[2];
    _Atomic int wake_pending;
} wayland_state;

static int32_t wayland_round_to_i32(double value) {
    if (value >= 2147483647.0) return 2147483647;
    if (value <= -2147483648.0) return -2147483648;
    return (int32_t)(value >= 0.0 ? value + 0.5 : value - 0.5);
}

static int wayland_bit_set(
    const uint8_t *bits, size_t bits_len, unsigned bit) {
    const size_t byte = bit / 8u;
    if (byte >= bits_len) return 0;
    return (bits[byte] >> (bit % 8u)) & 1u;
}

tact_control_role tactus_wayland_keycode_to_role(unsigned code) {
    return tactus_linux_keycode_to_role(code);
}

static uint32_t wayland_find_control_id(
    const wayland_device *dev, uint32_t native_type, uint32_t native_code) {
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].native_type == native_type &&
            dev->controls[i].native_code == native_code) {
            return dev->controls[i].id;
        }
    }
    return 0;
}

static uint32_t wayland_find_control_by_role(
    const wayland_device *dev, tact_control_role role) {
    if (role == TACT_ROLE_NONE) return 0;
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].role == role) return dev->controls[i].id;
    }
    return 0;
}

static int wayland_add_control(
    wayland_device *dev,
    tactus_control_desc **descs,
    size_t *count,
    size_t *capacity,
    const tactus_control_desc *src) {
    if (*count == *capacity) {
        const size_t next = *capacity ? *capacity * 2 : 32;
        tactus_control_desc *new_desc =
            (tactus_control_desc *)malloc(next * sizeof(*new_desc));
        wayland_control_map *new_map =
            (wayland_control_map *)malloc(next * sizeof(*new_map));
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
    (*descs)[*count] = *src;
    (*descs)[*count].flags &= ~(uint32_t)TACT_CONTROL_FLAG_VALUE_VALID;
    dev->controls[*count] = (wayland_control_map){
        .id = (uint32_t)(*count) + 1,
        .native_type = src->native_type,
        .native_code = src->native_code,
        .kind = src->kind,
        .role = src->role,
    };
    (*count)++;
    dev->control_count = *count;
    return 0;
}

static int wayland_add_output(
    wayland_device *dev,
    tactus_output_desc **descs,
    size_t *count,
    size_t *capacity,
    const tactus_output_desc *src) {
    if (*count == *capacity) {
        const size_t next = *capacity ? *capacity * 2u : 8u;
        if (next > SIZE_MAX / sizeof(**descs) ||
            next > SIZE_MAX / sizeof(*dev->outputs)) {
            return -1;
        }
        tactus_output_desc *new_desc =
            (tactus_output_desc *)malloc(next * sizeof(*new_desc));
        wayland_output_map *new_map =
            (wayland_output_map *)malloc(next * sizeof(*new_map));
        if (!new_desc || !new_map) {
            free(new_desc);
            free(new_map);
            return -1;
        }
        if (*count > 0) {
            memcpy(new_desc, *descs, *count * sizeof(*new_desc));
            memcpy(new_map, dev->outputs, *count * sizeof(*new_map));
        }
        free(*descs);
        free(dev->outputs);
        *descs = new_desc;
        dev->outputs = new_map;
        *capacity = next;
        dev->output_capacity = next;
    }
    (*descs)[*count] = *src;
    dev->outputs[*count] = (wayland_output_map){
        .id = (uint32_t)(*count) + 1u,
        .kind = src->kind,
        .native_type = src->native_type,
        .native_code = src->native_code,
    };
    (*count)++;
    dev->output_count = *count;
    return 0;
}

static void wayland_free_device(wayland_device *dev) {
    if (dev->evdev_fd >= 0) close(dev->evdev_fd);
    free(dev->controls);
    free(dev->outputs);
    memset(dev, 0, sizeof(*dev));
    dev->evdev_fd = -1;
    dev->ff_effect_id = -1;
}

static wayland_device *wayland_find_device(
    wayland_state *st, struct libinput_device *native) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i].native == native) return &st->devices[i];
    }
    return NULL;
}

#ifndef SW_LID
#define SW_LID 0x00
#endif
#ifndef SW_TABLET_MODE
#define SW_TABLET_MODE 0x01
#endif
#ifndef SW_KEYPAD_SLIDE
#define SW_KEYPAD_SLIDE 0x0a
#endif

/* libinput 1.31 added LIBINPUT_SWITCH_KEYPAD_SLIDE after LID (1) and
 * TABLET_MODE (2). Spell out its enum value so headers back to libinput 1.19
 * still compile. */
#define WAYLAND_LIBINPUT_SWITCH_KEYPAD_SLIDE 3u

static void wayland_open_evdev_node(wayland_device *dev) {
    const char *sysname = libinput_device_get_sysname(dev->native);
    if (!sysname || !sysname[0] || strchr(sysname, '/') != NULL) return;
    char path[WAYLAND_EVDEV_PATH_CAPACITY];
    const int length = snprintf(
        path, sizeof(path), "/dev/input/%s", sysname);
    if (length <= 0 || (size_t)length >= sizeof(path)) return;
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        dev->evdev_fd = fd;
        dev->evdev_writable = 1;
        return;
    }
    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        dev->evdev_fd = fd;
        dev->evdev_writable = 0;
    }
}

static const char *wayland_led_name(unsigned code) {
    switch (code) {
        case LED_NUML: return "Num Lock LED";
        case LED_CAPSL: return "Caps Lock LED";
        case LED_SCROLLL: return "Scroll Lock LED";
#ifdef LED_COMPOSE
        case LED_COMPOSE: return "Compose LED";
#endif
#ifdef LED_KANA
        case LED_KANA: return "Kana LED";
#endif
#ifdef LED_SLEEP
        case LED_SLEEP: return "Sleep LED";
#endif
#ifdef LED_SUSPEND
        case LED_SUSPEND: return "Suspend LED";
#endif
#ifdef LED_MUTE
        case LED_MUTE: return "Mute LED";
#endif
#ifdef LED_MISC
        case LED_MISC: return "Misc LED";
#endif
#ifdef LED_MAIL
        case LED_MAIL: return "Mail LED";
#endif
#ifdef LED_CHARGING
        case LED_CHARGING: return "Charging LED";
#endif
        default: return "LED";
    }
}

static int wayland_collect_outputs(
    wayland_device *dev,
    tactus_output_desc **out_descs,
    size_t *out_count) {
    *out_descs = NULL;
    *out_count = 0;
    if (dev->evdev_fd < 0) return 0;

    tactus_output_desc *descs = NULL;
    size_t count = 0;
    size_t capacity = 0;

    uint8_t led_bits[WAYLAND_LED_BITS];
    memset(led_bits, 0, sizeof(led_bits));
    if (ioctl(dev->evdev_fd, EVIOCGBIT(EV_LED, sizeof(led_bits)),
              led_bits) >= 0) {
        uint8_t led_state[WAYLAND_LED_BITS];
        memset(led_state, 0, sizeof(led_state));
        (void)ioctl(dev->evdev_fd, EVIOCGLED(sizeof(led_state)), led_state);
        for (unsigned code = 0; code <= LED_MAX; ++code) {
            if (!wayland_bit_set(led_bits, sizeof(led_bits), code)) continue;
            const tactus_output_desc output = {
                .kind = TACT_OUTPUT_KIND_LED,
                .usage_page = 0x08,
                .usage = code + 1u,
                .native_type = EV_LED,
                .native_code = code,
                .min_value = 0,
                .max_value = 1,
                .name = wayland_led_name(code),
            };
            if (wayland_add_output(
                    dev, &descs, &count, &capacity, &output) != 0) {
                goto fail;
            }
        }
    }

    uint8_t ff_bits[WAYLAND_FF_BITS];
    memset(ff_bits, 0, sizeof(ff_bits));
    if (ioctl(dev->evdev_fd, EVIOCGBIT(EV_FF, sizeof(ff_bits)),
              ff_bits) >= 0 &&
        wayland_bit_set(ff_bits, sizeof(ff_bits), FF_RUMBLE)) {
        const tactus_output_desc output = {
            .kind = TACT_OUTPUT_KIND_RUMBLE,
            .usage_page = 0x09,
            .usage = 0,
            .native_type = EV_FF,
            .native_code = FF_RUMBLE,
            .min_value = 0,
            .max_value = 65535,
            .name = "Rumble",
        };
        if (wayland_add_output(
                dev, &descs, &count, &capacity, &output) != 0) {
            goto fail;
        }
    }

    *out_descs = descs;
    *out_count = count;
    return 0;

fail:
    free(descs);
    free(dev->outputs);
    dev->outputs = NULL;
    dev->output_count = 0;
    dev->output_capacity = 0;
    return -1;
}

static int wayland_register_device(
    tact *core, wayland_state *st, struct libinput_device *native) {
    if (wayland_find_device(st, native)) return 0;

    const int has_keyboard = libinput_device_has_capability(
        native, LIBINPUT_DEVICE_CAP_KEYBOARD);
    const int has_pointer = libinput_device_has_capability(
        native, LIBINPUT_DEVICE_CAP_POINTER);
    const int has_switch = libinput_device_has_capability(
        native, LIBINPUT_DEVICE_CAP_SWITCH);
    const int has_tablet_tool = libinput_device_has_capability(
        native, LIBINPUT_DEVICE_CAP_TABLET_TOOL);
    const int has_tablet_pad = libinput_device_has_capability(
        native, LIBINPUT_DEVICE_CAP_TABLET_PAD);
    const int has_touch = libinput_device_has_capability(
        native, LIBINPUT_DEVICE_CAP_TOUCH);
    const int has_gesture = libinput_device_has_capability(
        native, LIBINPUT_DEVICE_CAP_GESTURE);
    if (!has_keyboard && !has_pointer && !has_switch &&
        !has_tablet_tool && !has_tablet_pad && !has_touch && !has_gesture) {
        return -1;
    }
    if (st->device_count == st->device_capacity) {
        if (st->device_capacity > SIZE_MAX / 2u) return -1;
        const size_t next =
            st->device_capacity ? st->device_capacity * 2u : 8u;
        if (next > SIZE_MAX / sizeof(wayland_device)) return -1;
        wayland_device *grown = (wayland_device *)realloc(
            st->devices, next * sizeof(*grown));
        if (!grown) return -1;
        st->devices = grown;
        st->device_capacity = next;
    }

    wayland_device dev;
    memset(&dev, 0, sizeof(dev));
    dev.native = native;
    dev.evdev_fd = -1;
    dev.ff_effect_id = -1;

    double device_width = 0.0;
    double device_height = 0.0;
    if (libinput_device_get_size(
            native, &device_width, &device_height) != 0) {
        device_width = 0.0;
        device_height = 0.0;
    }
    if (device_width < 0.0) device_width = 0.0;
    if (device_height < 0.0) device_height = 0.0;
    dev.tablet_width = device_width;
    dev.tablet_height = device_height;
    dev.touch_width = device_width;
    dev.touch_height = device_height;
    dev.gesture_width = device_width;
    dev.gesture_height = device_height;
    wayland_open_evdev_node(&dev);

    tactus_control_desc *descs = NULL;
    size_t count = 0;
    size_t capacity = 0;
    tactus_output_desc *out_descs = NULL;
    size_t out_count = 0;

    if (has_pointer) {
        const tactus_control_desc pointer_controls[] = {
            {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = TACT_ROLE_POINTER_X,
                .native_type = EV_REL,
                .native_code = REL_X,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = "Pointer X",
                .unit = "count",
            },
            {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = TACT_ROLE_POINTER_Y,
                .native_type = EV_REL,
                .native_code = REL_Y,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = "Pointer Y",
                .unit = "count",
            },
            {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = TACT_ROLE_WHEEL_X,
                .native_type = EV_REL,
                .native_code = REL_HWHEEL,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = "Wheel X",
                .unit = "120 per detent",
            },
            {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = TACT_ROLE_WHEEL_Y,
                .native_type = EV_REL,
                .native_code = REL_WHEEL,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = "Wheel Y",
                .unit = "120 per detent",
            },
            {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = TACT_ROLE_WHEEL_X,
                .native_type = WAYLAND_NATIVE_SCROLL_CONTINUOUS,
                .native_code = WAYLAND_SCROLL_CONT_X,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = "Continuous Scroll X",
                .unit = "continuous relative units",
            },
            {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = TACT_ROLE_WHEEL_Y,
                .native_type = WAYLAND_NATIVE_SCROLL_CONTINUOUS,
                .native_code = WAYLAND_SCROLL_CONT_Y,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = "Continuous Scroll Y",
                .unit = "continuous relative units",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .role = TACT_ROLE_POINTER_BUTTON_LEFT,
                .usage_page = 0x09,
                .native_type = EV_KEY,
                .native_code = BTN_LEFT,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Left Button",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .role = TACT_ROLE_POINTER_BUTTON_RIGHT,
                .usage_page = 0x09,
                .native_type = EV_KEY,
                .native_code = BTN_RIGHT,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Right Button",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .role = TACT_ROLE_POINTER_BUTTON_MIDDLE,
                .usage_page = 0x09,
                .native_type = EV_KEY,
                .native_code = BTN_MIDDLE,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Middle Button",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .role = TACT_ROLE_POINTER_BUTTON_BACK,
                .usage_page = 0x09,
                .native_type = EV_KEY,
                .native_code = BTN_SIDE,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Back Button",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .role = TACT_ROLE_POINTER_BUTTON_FORWARD,
                .usage_page = 0x09,
                .native_type = EV_KEY,
                .native_code = BTN_EXTRA,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Forward Button",
            },
        };
        for (size_t i = 0; i < sizeof(pointer_controls) / sizeof(pointer_controls[0]); ++i) {
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity,
                    &pointer_controls[i]) != 0) goto fail;
        }
        dev.x_id = 1;
        dev.y_id = 2;
        dev.wheel_x_id = 3;
        dev.wheel_y_id = 4;
    }

    if (has_keyboard) {
        for (unsigned code = 0; code <= KEY_MAX; ++code) {
            const tact_control_role role =
                tactus_linux_keycode_to_role(code);
            if (role == TACT_ROLE_NONE) continue;
            const tactus_control_desc key = {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .role = role,
                .usage_page = 0x07,
                .native_type = EV_KEY,
                .native_code = code,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Keyboard Key",
            };
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity, &key) != 0) goto fail;
        }
    }

    if (has_switch) {
        static const struct {
            uint32_t code;
            tact_control_role role;
            const char *name;
        } switches[] = {
            { SW_LID, TACT_ROLE_SWITCH_LID, "Lid Switch" },
            { SW_TABLET_MODE, TACT_ROLE_SWITCH_TABLET_MODE,
              "Tablet Mode Switch" },
            { SW_KEYPAD_SLIDE, TACT_ROLE_NONE, "Keypad Slide Switch" },
        };
        for (size_t i = 0; i < sizeof(switches) / sizeof(switches[0]); ++i) {
            const tactus_control_desc sw = {
                .kind = TACT_CONTROL_KIND_SWITCH,
                .role = switches[i].role,
                .native_type = EV_SW,
                .native_code = switches[i].code,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = switches[i].name,
                .unit = NULL,
            };
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity, &sw) != 0) goto fail;
        }
    }

    if (has_tablet_tool) {
        const tactus_control_desc tablet_axes[] = {
            {
                .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                .usage_page = 0x01,
                .usage = 0x30,
                .native_type = WAYLAND_NATIVE_TABLET_AXIS,
                .native_code = WAYLAND_TABLET_X,
                .min_value = 0,
                .max_value = TACT_AXIS_FULL_SCALE,
                .neutral_value = 0,
                .name = "Tablet X",
                .unit = "normalized",
            },
            {
                .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                .usage_page = 0x01,
                .usage = 0x31,
                .native_type = WAYLAND_NATIVE_TABLET_AXIS,
                .native_code = WAYLAND_TABLET_Y,
                .min_value = 0,
                .max_value = TACT_AXIS_FULL_SCALE,
                .neutral_value = 0,
                .name = "Tablet Y",
                .unit = "normalized",
            },
            {
                .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                .usage_page = 0x0D,
                .usage = 0x30,
                .native_type = WAYLAND_NATIVE_TABLET_AXIS,
                .native_code = WAYLAND_TABLET_PRESSURE,
                .min_value = 0,
                .max_value = TACT_AXIS_FULL_SCALE,
                .neutral_value = 0,
                .name = "Tablet Pressure",
                .unit = "normalized",
            },
            {
                .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                .usage_page = 0x01,
                .usage = 0x32,
                .native_type = WAYLAND_NATIVE_TABLET_AXIS,
                .native_code = WAYLAND_TABLET_DISTANCE,
                .min_value = 0,
                .max_value = TACT_AXIS_FULL_SCALE,
                .neutral_value = 0,
                .name = "Tablet Distance",
                .unit = "normalized",
            },
            {
                .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                .flags = TACT_CONTROL_FLAG_BIPOLAR,
                .usage_page = 0x0D,
                .usage = 0x3D,
                .native_type = WAYLAND_NATIVE_TABLET_AXIS,
                .native_code = WAYLAND_TABLET_TILT_X,
                .min_value = -TACT_AXIS_FULL_SCALE,
                .max_value = TACT_AXIS_FULL_SCALE,
                .neutral_value = 0,
                .name = "Tablet Tilt X",
                .unit = "normalized degrees",
            },
            {
                .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                .flags = TACT_CONTROL_FLAG_BIPOLAR,
                .usage_page = 0x0D,
                .usage = 0x3E,
                .native_type = WAYLAND_NATIVE_TABLET_AXIS,
                .native_code = WAYLAND_TABLET_TILT_Y,
                .min_value = -TACT_AXIS_FULL_SCALE,
                .max_value = TACT_AXIS_FULL_SCALE,
                .neutral_value = 0,
                .name = "Tablet Tilt Y",
                .unit = "normalized degrees",
            },
            {
                .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
                .role = TACT_ROLE_WHEEL_Y,
                .usage_page = 0x01,
                .usage = 0x38,
                .native_type = WAYLAND_NATIVE_TABLET_AXIS,
                .native_code = WAYLAND_TABLET_WHEEL,
                .min_value = INT32_MIN,
                .max_value = INT32_MAX,
                .neutral_value = 0,
                .name = "Tool Wheel",
                .unit = "120 per detent",
            },
        };
        for (size_t i = 0; i < sizeof(tablet_axes) / sizeof(tablet_axes[0]); ++i) {
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity,
                    &tablet_axes[i]) != 0) goto fail;
        }

        const tactus_control_desc tool_controls[] = {
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .usage_page = 0x0D,
                .usage = 0x42,
                .native_type = EV_KEY,
                .native_code = BTN_TOUCH,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Tablet Tip",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .native_type = EV_KEY,
                .native_code = BTN_STYLUS,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Tablet Button Stylus",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .native_type = EV_KEY,
                .native_code = BTN_STYLUS2,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Tablet Button Stylus 2",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .native_type = EV_KEY,
                .native_code = BTN_SIDE,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Tablet Button Side",
            },
            {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .native_type = EV_KEY,
                .native_code = BTN_EXTRA,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Tablet Button Extra",
            },
        };
        for (size_t i = 0; i < sizeof(tool_controls) / sizeof(tool_controls[0]); ++i) {
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity,
                    &tool_controls[i]) != 0) goto fail;
        }

        static const char *const tool_names[] = {
            "Tool Pen", "Tool Eraser", "Tool Brush", "Tool Pencil",
            "Tool Airbrush", "Tool Mouse", "Tool Lens",
        };
        for (unsigned type = LIBINPUT_TABLET_TOOL_TYPE_PEN;
             type <= LIBINPUT_TABLET_TOOL_TYPE_LENS; ++type) {
            const size_t name_index = (size_t)type -
                (size_t)LIBINPUT_TABLET_TOOL_TYPE_PEN;
            if (name_index >= sizeof(tool_names) / sizeof(tool_names[0])) break;
            const tactus_control_desc tool = {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .native_type = WAYLAND_NATIVE_TABLET_TOOL,
                .native_code = type,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = tool_names[name_index],
            };
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity, &tool) != 0) goto fail;
        }
    }

    if (has_tablet_pad) {
        int nbuttons = libinput_device_tablet_pad_get_num_buttons(native);
        int nrings = libinput_device_tablet_pad_get_num_rings(native);
        int nstrips = libinput_device_tablet_pad_get_num_strips(native);
        if (nbuttons < 0) nbuttons = 0;
        if (nrings < 0) nrings = 0;
        if (nstrips < 0) nstrips = 0;
        if (nbuttons > 256) nbuttons = 256;
        if (nrings > 256) nrings = 256;
        if (nstrips > 256) nstrips = 256;
        for (int i = 0; i < nbuttons; ++i) {
            const tactus_control_desc button = {
                .kind = TACT_CONTROL_KIND_BUTTON,
                .native_type = WAYLAND_NATIVE_TABLET_PAD_BUTTON,
                .native_code = (uint32_t)i,
                .min_value = 0,
                .max_value = 1,
                .neutral_value = 0,
                .name = "Tablet Pad Button",
            };
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity, &button) != 0) goto fail;
        }
        for (int i = 0; i < nrings; ++i) {
            const tactus_control_desc ring = {
                .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                .native_type = WAYLAND_NATIVE_TABLET_PAD_RING,
                .native_code = (uint32_t)i,
                .min_value = 0,
                .max_value = TACT_AXIS_FULL_SCALE,
                .neutral_value = 0,
                .name = "Tablet Pad Ring",
                .unit = "normalized",
            };
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity, &ring) != 0) goto fail;
        }
        for (int i = 0; i < nstrips; ++i) {
            const tactus_control_desc strip = {
                .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
                .native_type = WAYLAND_NATIVE_TABLET_PAD_STRIP,
                .native_code = (uint32_t)i,
                .min_value = 0,
                .max_value = TACT_AXIS_FULL_SCALE,
                .neutral_value = 0,
                .name = "Tablet Pad Strip",
                .unit = "normalized",
            };
            if (wayland_add_control(
                    &dev, &descs, &count, &capacity, &strip) != 0) goto fail;
        }
    }

    if (count == 0) goto fail;

    if (wayland_collect_outputs(&dev, &out_descs, &out_count) != 0) {
        goto fail;
    }

    const char *name = libinput_device_get_name(native);
    if (!name || !name[0]) name = "libinput device";
    uint32_t class_flags = 0;
    if (has_keyboard) class_flags |= TACT_DEVICE_CLASS_KEYBOARD;
    if (has_pointer) class_flags |= TACT_DEVICE_CLASS_POINTER;
    if (has_tablet_tool || has_tablet_pad) class_flags |= TACT_DEVICE_CLASS_TABLET;
    if (has_switch) class_flags |= TACT_DEVICE_CLASS_SWITCH;
    if (class_flags == 0) class_flags = TACT_DEVICE_CLASS_OTHER;

    uint32_t max_contacts = 0;
    if (has_touch) max_contacts += WAYLAND_DEFAULT_TOUCH_COUNT;
    if (has_tablet_tool) max_contacts += 1u;

    const tactus_device_desc desc = {
        .class_flags = class_flags,
        .vendor_id = (uint32_t)libinput_device_get_id_vendor(native),
        .product_id = (uint32_t)libinput_device_get_id_product(native),
#ifdef TACTUS_LIBINPUT_HAS_BUSTYPE
        .bus = (uint32_t)libinput_device_get_id_bustype(native),
#else
        .bus = 0,
#endif
        .name = name,
        .controls = descs,
        .control_count = (uint32_t)count,
        .max_contacts = max_contacts,
        .outputs = out_count ? out_descs : NULL,
        .output_count = (uint32_t)out_count,
    };
    dev.token = tactus_core_register_device(core, &desc);
    free(descs);
    free(out_descs);
    if (!dev.token) {
        wayland_free_device(&dev);
        return -1;
    }
    st->devices[st->device_count++] = dev;
    return 0;

fail:
    free(descs);
    free(out_descs);
    wayland_free_device(&dev);
    return -1;
}

static void wayland_unregister_device(
    tact *core, wayland_state *st, struct libinput_device *native) {
    wayland_device *dev = wayland_find_device(st, native);
    if (!dev) return;
    const size_t index = (size_t)(dev - st->devices);
    if (dev->token) tactus_core_unregister_device(core, dev->token);
    wayland_free_device(&st->devices[index]);
    st->device_count--;
    if (index != st->device_count) {
        st->devices[index] = st->devices[st->device_count];
    }
    memset(&st->devices[st->device_count], 0, sizeof(st->devices[0]));
}

static void wayland_free_devices(wayland_state *st) {
    for (size_t i = 0; i < st->device_count; ++i) {
        wayland_free_device(&st->devices[i]);
    }
    free(st->devices);
    st->devices = NULL;
    st->device_count = 0;
    st->device_capacity = 0;
}

static int32_t wayland_clamp_i32(int64_t value) {
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int32_t)value;
}

static int32_t wayland_unit_axis(double value) {
    if (value != value) return 0;
    if (value <= 0.0) return 0;
    if (value >= 1.0) return TACT_AXIS_FULL_SCALE;
    return wayland_round_to_i32(value * (double)TACT_AXIS_FULL_SCALE);
}

static int32_t wayland_bipolar_axis(double value) {
    if (value != value) return 0;
    if (value <= -1.0) return -TACT_AXIS_FULL_SCALE;
    if (value >= 1.0) return TACT_AXIS_FULL_SCALE;
    return wayland_round_to_i32(value * (double)TACT_AXIS_FULL_SCALE);
}

static void wayland_append_entry(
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

static tactus_submit_time wayland_time_usec(uint64_t usec) {
    tactus_submit_time time;
    memset(&time, 0, sizeof(time));
    time.receipt_ns = tact_now_ns();
    uint64_t ns = 0;
    if (usec != 0 && tactus_timestamp_from_usec(usec, &ns) && ns != 0) {
        time.event_ns = ns;
        time.source = TACT_TIMESTAMP_KERNEL;
        time.resolution_ns = 1000;
    } else {
        time.event_ns = time.receipt_ns;
        time.source = TACT_TIMESTAMP_RECEIPT;
        time.resolution_ns = 0;
    }
    return time;
}

static void wayland_emit_pointer_axes(
    tact *core, wayland_device *dev, int32_t x, int32_t y,
    const tactus_submit_time *time) {
    tactus_frame_entry entries[2];
    size_t count = 0;
    if (x != 0) wayland_append_entry(entries, &count, 2, dev->x_id, x);
    if (y != 0) wayland_append_entry(entries, &count, 2, dev->y_id, y);
    if (count == 0) return;
    tactus_core_submit_frame_timed(
        core, dev->token, time, 0, entries, count);
}

static int wayland_emit_wheel(
    tact *core, wayland_device *dev, int32_t x, int32_t y,
    const tactus_submit_time *time) {
    tactus_frame_entry entries[2];
    size_t count = 0;
    if (x != 0) wayland_append_entry(entries, &count, 2, dev->wheel_x_id, x);
    if (y != 0) wayland_append_entry(entries, &count, 2, dev->wheel_y_id, y);
    if (count == 0) return 0;
    tactus_core_submit_frame_timed(
        core, dev->token, time, 0, entries, count);
    return 0;
}

static int wayland_emit_continuous_scroll(
    tact *core, wayland_device *dev, int32_t x, int32_t y,
    const tactus_submit_time *time) {
    const uint32_t x_id = wayland_find_control_id(
        dev, WAYLAND_NATIVE_SCROLL_CONTINUOUS, WAYLAND_SCROLL_CONT_X);
    const uint32_t y_id = wayland_find_control_id(
        dev, WAYLAND_NATIVE_SCROLL_CONTINUOUS, WAYLAND_SCROLL_CONT_Y);
    tactus_frame_entry entries[2];
    size_t count = 0;
    if (x != 0) wayland_append_entry(entries, &count, 2, x_id, x);
    if (y != 0) wayland_append_entry(entries, &count, 2, y_id, y);
    if (count == 0) return 0;
    tactus_core_submit_frame_timed(
        core, dev->token, time, 0, entries, count);
    return 0;
}

static void wayland_append_tablet_axes(
    wayland_device *dev, struct libinput_event_tablet_tool *te,
    tactus_frame_entry *entries, size_t *count, size_t capacity) {
    const uint32_t x_id = wayland_find_control_id(
        dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_X);
    const uint32_t y_id = wayland_find_control_id(
        dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_Y);
    if (libinput_event_tablet_tool_x_has_changed(te) &&
        dev->tablet_width > 0.0) {
        const double x = libinput_event_tablet_tool_get_x(te);
        wayland_append_entry(
            entries, count, capacity, x_id,
            wayland_unit_axis(x / dev->tablet_width));
    }
    if (libinput_event_tablet_tool_y_has_changed(te) &&
        dev->tablet_height > 0.0) {
        const double y = libinput_event_tablet_tool_get_y(te);
        wayland_append_entry(
            entries, count, capacity, y_id,
            wayland_unit_axis(y / dev->tablet_height));
    }
    if (libinput_event_tablet_tool_pressure_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_PRESSURE);
        wayland_append_entry(
            entries, count, capacity, id,
            wayland_unit_axis(
                libinput_event_tablet_tool_get_pressure(te)));
    }
    if (libinput_event_tablet_tool_distance_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_DISTANCE);
        wayland_append_entry(
            entries, count, capacity, id,
            wayland_unit_axis(
                libinput_event_tablet_tool_get_distance(te)));
    }
    if (libinput_event_tablet_tool_tilt_x_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_TILT_X);
        wayland_append_entry(
            entries, count, capacity, id,
            wayland_bipolar_axis(
                libinput_event_tablet_tool_get_tilt_x(te) / 90.0));
    }
    if (libinput_event_tablet_tool_tilt_y_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_TILT_Y);
        wayland_append_entry(
            entries, count, capacity, id,
            wayland_bipolar_axis(
                libinput_event_tablet_tool_get_tilt_y(te) / 90.0));
    }
    if (libinput_event_tablet_tool_wheel_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_WHEEL);
        const int delta_discrete =
            libinput_event_tablet_tool_get_wheel_delta_discrete(te);
        const int64_t scaled = delta_discrete != 0
            ? (int64_t)delta_discrete * 120
            : (int64_t)wayland_round_to_i32(
                libinput_event_tablet_tool_get_wheel_delta(te) * 8.0);
        const int32_t value = wayland_clamp_i32(scaled);
        if (value != 0) {
            wayland_append_entry(entries, count, capacity, id, value);
        }
    }
}

static void wayland_submit_entries(
    tact *core, wayland_device *dev,
    const tactus_frame_entry *entries, size_t count,
    const tactus_submit_time *time) {
    if (count == 0) return;
    tactus_core_submit_frame_timed(
        core, dev->token, time, 0, entries, count);
}

static void wayland_submit_tablet_contact(
    tact *core, wayland_device *dev,
    struct libinput_event_tablet_tool *te,
    const tactus_submit_time *time,
    tact_contact_phase phase, uint32_t tablet_contact_id);

static uint32_t wayland_tablet_contact_id(const wayland_device *dev) {
    size_t touch_slots = 0;
    for (size_t i = 0; i < TACTUS_MAX_CONTACTS; ++i) {
        if (dev->touch_contacts[i].id != 0 ||
            dev->touch_contacts[i].active) {
            ++touch_slots;
        }
    }
    (void)touch_slots;
    return WAYLAND_DEFAULT_TOUCH_COUNT + 1u;
}

static void wayland_handle_tablet_event(
    tact *core, wayland_device *dev, struct libinput_event *event,
    enum libinput_event_type type) {
    struct libinput_event_tablet_tool *te =
        libinput_event_get_tablet_tool_event(event);
    if (!te) return;

    const tactus_submit_time time = wayland_time_usec(
        libinput_event_tablet_tool_get_time_usec(te));
    tactus_frame_entry entries[12];
    size_t count = 0;

    if (type == LIBINPUT_EVENT_TABLET_TOOL_AXIS) {
        wayland_append_tablet_axes(
            dev, te, entries, &count, sizeof(entries) / sizeof(entries[0]));
        wayland_submit_entries(core, dev, entries, count, &time);
        if (dev->tool_contact_active) {
            wayland_submit_tablet_contact(
                core, dev, te, &time, TACT_CONTACT_PHASE_UPDATE,
                wayland_tablet_contact_id(dev));
        }
        return;
    }

    if (type == LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY) {
        wayland_append_tablet_axes(
            dev, te, entries, &count, sizeof(entries) / sizeof(entries[0]));
        struct libinput_tablet_tool *tool =
            libinput_event_tablet_tool_get_tool(te);
        const enum libinput_tablet_tool_type tool_type = tool
            ? libinput_tablet_tool_get_type(tool)
            : (enum libinput_tablet_tool_type)0;
        const uint32_t tool_id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_TOOL, (uint32_t)tool_type);
        const enum libinput_tablet_tool_proximity_state state =
            libinput_event_tablet_tool_get_proximity_state(te);
        if (state == LIBINPUT_TABLET_TOOL_PROXIMITY_STATE_OUT) {
            if (dev->tool_contact_active) {
                wayland_submit_tablet_contact(
                    core, dev, te, &time, TACT_CONTACT_PHASE_CANCEL,
                    wayland_tablet_contact_id(dev));
            }
            if (dev->active_tool_id != 0) {
                wayland_append_entry(
                    entries, &count,
                    sizeof(entries) / sizeof(entries[0]),
                    dev->active_tool_id, 0);
                dev->active_tool_id = 0;
            }
        } else {
            if (dev->active_tool_id != 0 &&
                dev->active_tool_id != tool_id) {
                wayland_append_entry(
                    entries, &count,
                    sizeof(entries) / sizeof(entries[0]),
                    dev->active_tool_id, 0);
                dev->active_tool_id = 0;
            }
            if (tool_id != 0) {
                wayland_append_entry(
                    entries, &count,
                    sizeof(entries) / sizeof(entries[0]),
                    tool_id, 1);
                dev->active_tool_id = tool_id;
            }
        }
        wayland_submit_entries(core, dev, entries, count, &time);
        return;
    }

    if (type == LIBINPUT_EVENT_TABLET_TOOL_TIP) {
        wayland_append_tablet_axes(
            dev, te, entries, &count, sizeof(entries) / sizeof(entries[0]));
        const uint32_t tip_id = wayland_find_control_id(
            dev, EV_KEY, BTN_TOUCH);
        const int pressed =
            libinput_event_tablet_tool_get_tip_state(te) ==
            LIBINPUT_TABLET_TOOL_TIP_DOWN;
        wayland_append_entry(
            entries, &count, sizeof(entries) / sizeof(entries[0]),
            tip_id, pressed ? 1 : 0);
        wayland_submit_entries(core, dev, entries, count, &time);
        if (pressed && !dev->tool_contact_active) {
            wayland_submit_tablet_contact(
                core, dev, te, &time, TACT_CONTACT_PHASE_BEGIN,
                wayland_tablet_contact_id(dev));
        } else if (!pressed && dev->tool_contact_active) {
            wayland_submit_tablet_contact(
                core, dev, te, &time, TACT_CONTACT_PHASE_END,
                wayland_tablet_contact_id(dev));
        } else if (pressed && dev->tool_contact_active) {
            wayland_submit_tablet_contact(
                core, dev, te, &time, TACT_CONTACT_PHASE_UPDATE,
                wayland_tablet_contact_id(dev));
        }
        return;
    }

    if (type == LIBINPUT_EVENT_TABLET_TOOL_BUTTON) {
        const uint32_t button =
            libinput_event_tablet_tool_get_button(te);
        const uint32_t id = wayland_find_control_id(dev, EV_KEY, button);
        const int pressed =
            libinput_event_tablet_tool_get_button_state(te) ==
            LIBINPUT_BUTTON_STATE_PRESSED;
        wayland_append_entry(
            entries, &count, sizeof(entries) / sizeof(entries[0]),
            id, pressed ? 1 : 0);
        wayland_submit_entries(core, dev, entries, count, &time);
    }
}

static void wayland_handle_tablet_pad_event(
    tact *core, wayland_device *dev, struct libinput_event *event,
    enum libinput_event_type type) {
    struct libinput_event_tablet_pad *pe =
        libinput_event_get_tablet_pad_event(event);
    if (!pe) return;
    const tactus_submit_time time = wayland_time_usec(
        libinput_event_tablet_pad_get_time_usec(pe));
    tactus_frame_entry entry = { .control_id = 0, .value = 0, .flags = 0 };
    if (type == LIBINPUT_EVENT_TABLET_PAD_BUTTON) {
        const uint32_t index =
            (uint32_t)libinput_event_tablet_pad_get_button_number(pe);
        entry.control_id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_PAD_BUTTON, index);
        entry.value =
            libinput_event_tablet_pad_get_button_state(pe) ==
            LIBINPUT_BUTTON_STATE_PRESSED ? 1 : 0;
    } else if (type == LIBINPUT_EVENT_TABLET_PAD_RING) {
        const uint32_t index =
            (uint32_t)libinput_event_tablet_pad_get_ring_number(pe);
        const double position =
            libinput_event_tablet_pad_get_ring_position(pe);
        entry.control_id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_PAD_RING, index);
        entry.value = position >= 0.0
            ? wayland_unit_axis(position / 360.0)
            : 0;
    } else if (type == LIBINPUT_EVENT_TABLET_PAD_STRIP) {
        const uint32_t index =
            (uint32_t)libinput_event_tablet_pad_get_strip_number(pe);
        const double position =
            libinput_event_tablet_pad_get_strip_position(pe);
        entry.control_id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_PAD_STRIP, index);
        entry.value = position >= 0.0
            ? wayland_unit_axis(position)
            : 0;
    } else {
        return;
    }
    if (entry.control_id == 0) return;
    tactus_core_submit_frame_timed(core, dev->token, &time, 0, &entry, 1);
}

static uint32_t wayland_switch_code(unsigned sw) {
    switch (sw) {
        case LIBINPUT_SWITCH_LID: return SW_LID;
        case LIBINPUT_SWITCH_TABLET_MODE: return SW_TABLET_MODE;
        case WAYLAND_LIBINPUT_SWITCH_KEYPAD_SLIDE: return SW_KEYPAD_SLIDE;
        default: return 0;
    }
}

static void wayland_handle_switch_event(
    tact *core, wayland_device *dev, struct libinput_event *event) {
    struct libinput_event_switch *se =
        libinput_event_get_switch_event(event);
    if (!se) return;
    const tactus_submit_time time = wayland_time_usec(
        libinput_event_switch_get_time_usec(se));
    const uint32_t code =
        wayland_switch_code((unsigned)libinput_event_switch_get_switch(se));
    if (code == 0) return;
    uint32_t id = wayland_find_control_id(dev, EV_SW, code);
    if (id == 0 && code == SW_LID) {
        id = wayland_find_control_by_role(dev, TACT_ROLE_SWITCH_LID);
    } else if (id == 0 && code == SW_TABLET_MODE) {
        id = wayland_find_control_by_role(
            dev, TACT_ROLE_SWITCH_TABLET_MODE);
    }
    if (id == 0) return;
    const tactus_frame_entry entry = {
        .control_id = id,
        .value = libinput_event_switch_get_switch_state(se) ==
            LIBINPUT_SWITCH_STATE_ON ? 1 : 0,
        .flags = 0,
    };
    tactus_core_submit_frame_timed(core, dev->token, &time, 0, &entry, 1);
}

static tact_contact_tool wayland_tablet_tool_kind(
    struct libinput_event_tablet_tool *te) {
    struct libinput_tablet_tool *tool =
        libinput_event_tablet_tool_get_tool(te);
    if (!tool) return TACT_CONTACT_TOOL_PEN;
    switch (libinput_tablet_tool_get_type(tool)) {
        case LIBINPUT_TABLET_TOOL_TYPE_ERASER:
            return TACT_CONTACT_TOOL_ERASER;
        case LIBINPUT_TABLET_TOOL_TYPE_PEN:
        case LIBINPUT_TABLET_TOOL_TYPE_BRUSH:
        case LIBINPUT_TABLET_TOOL_TYPE_PENCIL:
        case LIBINPUT_TABLET_TOOL_TYPE_AIRBRUSH:
            return TACT_CONTACT_TOOL_PEN;
        default:
            return TACT_CONTACT_TOOL_PEN;
    }
}

static void wayland_submit_tablet_contact(
    tact *core, wayland_device *dev,
    struct libinput_event_tablet_tool *te,
    const tactus_submit_time *time,
    tact_contact_phase phase, uint32_t tablet_contact_id) {
    const double width = dev->tablet_width;
    const double height = dev->tablet_height;
    double x = 0.0;
    double y = 0.0;
    if (libinput_event_tablet_tool_x_has_changed(te) && width > 0.0) {
        x = libinput_event_tablet_tool_get_x(te) / width;
    } else if (dev->tool_contact_active) {
        x = (double)dev->tool_contact.x / (double)TACT_AXIS_FULL_SCALE;
    }
    if (libinput_event_tablet_tool_y_has_changed(te) && height > 0.0) {
        y = libinput_event_tablet_tool_get_y(te) / height;
    } else if (dev->tool_contact_active) {
        y = (double)dev->tool_contact.y / (double)TACT_AXIS_FULL_SCALE;
    }
    int32_t pressure = 0;
    if (libinput_event_tablet_tool_pressure_has_changed(te)) {
        pressure = wayland_unit_axis(
            libinput_event_tablet_tool_get_pressure(te));
    } else if (dev->tool_contact_active) {
        pressure = dev->tool_contact.pressure;
    }
    int32_t tilt_x = 0;
    int32_t tilt_y = 0;
    if (libinput_event_tablet_tool_tilt_x_has_changed(te)) {
        tilt_x = wayland_bipolar_axis(
            libinput_event_tablet_tool_get_tilt_x(te) / 90.0);
    } else if (dev->tool_contact_active) {
        tilt_x = dev->tool_contact.tilt_x;
    }
    if (libinput_event_tablet_tool_tilt_y_has_changed(te)) {
        tilt_y = wayland_bipolar_axis(
            libinput_event_tablet_tool_get_tilt_y(te) / 90.0);
    } else if (dev->tool_contact_active) {
        tilt_y = dev->tool_contact.tilt_y;
    }
    dev->tool_contact = (tact_contact_event){
        .contact_id = tablet_contact_id,
        .phase = phase,
        .tool = wayland_tablet_tool_kind(te),
        .x = wayland_unit_axis(x),
        .y = wayland_unit_axis(y),
        .pressure = pressure,
        .tilt_x = tilt_x,
        .tilt_y = tilt_y,
    };
    tactus_core_submit_contact_timed(
        core, dev->token, time, 0, &dev->tool_contact);
    if (phase == TACT_CONTACT_PHASE_END ||
        phase == TACT_CONTACT_PHASE_CANCEL) {
        dev->tool_contact_active = 0;
    } else {
        dev->tool_contact_active = 1;
    }
}

static void wayland_handle_touch_event(
    tact *core, wayland_device *dev, struct libinput_event *event,
    enum libinput_event_type type) {
    struct libinput_event_touch *te = libinput_event_get_touch_event(event);
    if (!te) return;
    const int32_t seat_slot = libinput_event_touch_get_seat_slot(te);
    int32_t index = seat_slot >= 0 ? seat_slot : 0;
    if (index >= (int32_t)TACTUS_MAX_CONTACTS) index = 0;
    wayland_touch_contact *slot = &dev->touch_contacts[index];
    const uint32_t contact_id = (uint32_t)seat_slot + 1u;
    const tactus_submit_time time = wayland_time_usec(
        libinput_event_touch_get_time_usec(te));
    tact_contact_event contact;
    memset(&contact, 0, sizeof(contact));
    contact.contact_id = contact_id;
    contact.tool = TACT_CONTACT_TOOL_FINGER;

    switch (type) {
        case LIBINPUT_EVENT_TOUCH_DOWN:
        case LIBINPUT_EVENT_TOUCH_MOTION: {
            const int32_t x = wayland_round_to_i32(
                libinput_event_touch_get_x_transformed(
                    te, (uint32_t)TACT_AXIS_FULL_SCALE));
            const int32_t y = wayland_round_to_i32(
                libinput_event_touch_get_y_transformed(
                    te, (uint32_t)TACT_AXIS_FULL_SCALE));
            slot->id = contact_id;
            slot->x = x;
            slot->y = y;
            contact.phase = type == LIBINPUT_EVENT_TOUCH_DOWN
                ? TACT_CONTACT_PHASE_BEGIN
                : TACT_CONTACT_PHASE_UPDATE;
            contact.x = x;
            contact.y = y;
            if (type == LIBINPUT_EVENT_TOUCH_DOWN ||
                slot->active) {
                slot->active = 1;
                tactus_core_submit_contact_timed(
                    core, dev->token, &time, 0, &contact);
            }
            break;
        }
        case LIBINPUT_EVENT_TOUCH_UP:
        case LIBINPUT_EVENT_TOUCH_CANCEL: {
            if (!slot->active) break;
            contact.phase = type == LIBINPUT_EVENT_TOUCH_UP
                ? TACT_CONTACT_PHASE_END
                : TACT_CONTACT_PHASE_CANCEL;
            contact.x = slot->x;
            contact.y = slot->y;
            slot->active = 0;
            tactus_core_submit_contact_timed(
                core, dev->token, &time, 0, &contact);
            break;
        }
        default:
            break;
    }
}

static void wayland_handle_gesture_event(
    tact *core, wayland_device *dev, struct libinput_event *event,
    enum libinput_event_type type) {
    struct libinput_event_gesture *ge =
        libinput_event_get_gesture_event(event);
    if (!ge) return;
    tact_gesture_event gesture;
    memset(&gesture, 0, sizeof(gesture));
    gesture.fingers =
        (uint32_t)libinput_event_gesture_get_finger_count(ge);
    switch (type) {
        case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
            gesture.kind = TACT_GESTURE_SWIPE;
            gesture.phase = TACT_GESTURE_PHASE_BEGIN;
            break;
        case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
            gesture.kind = TACT_GESTURE_SWIPE;
            gesture.phase = TACT_GESTURE_PHASE_UPDATE;
            break;
        case LIBINPUT_EVENT_GESTURE_SWIPE_END:
            gesture.kind = TACT_GESTURE_SWIPE;
            gesture.phase = libinput_event_gesture_get_cancelled(ge)
                ? TACT_GESTURE_PHASE_CANCEL
                : TACT_GESTURE_PHASE_END;
            break;
        case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
            gesture.kind = TACT_GESTURE_PINCH;
            gesture.phase = TACT_GESTURE_PHASE_BEGIN;
            break;
        case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
            gesture.kind = TACT_GESTURE_PINCH;
            gesture.phase = TACT_GESTURE_PHASE_UPDATE;
            break;
        case LIBINPUT_EVENT_GESTURE_PINCH_END:
            gesture.kind = TACT_GESTURE_PINCH;
            gesture.phase = libinput_event_gesture_get_cancelled(ge)
                ? TACT_GESTURE_PHASE_CANCEL
                : TACT_GESTURE_PHASE_END;
            break;
        case LIBINPUT_EVENT_GESTURE_HOLD_BEGIN:
            gesture.kind = TACT_GESTURE_HOLD;
            gesture.phase = TACT_GESTURE_PHASE_BEGIN;
            break;
        case LIBINPUT_EVENT_GESTURE_HOLD_END:
            gesture.kind = TACT_GESTURE_HOLD;
            gesture.phase = TACT_GESTURE_PHASE_END;
            break;
        default:
            return;
    }

    if (gesture.kind == TACT_GESTURE_SWIPE ||
        gesture.kind == TACT_GESTURE_PINCH) {
        const double dx = libinput_event_gesture_get_dx(ge);
        const double dy = libinput_event_gesture_get_dy(ge);
        const double span_x = dev->gesture_width > 0.0
            ? dev->gesture_width * WAYLAND_GESTURE_COUNTS_PER_MM
            : WAYLAND_GESTURE_FALLBACK_COUNTS;
        const double span_y = dev->gesture_height > 0.0
            ? dev->gesture_height * WAYLAND_GESTURE_COUNTS_PER_MM
            : WAYLAND_GESTURE_FALLBACK_COUNTS;
        const double nx = span_x > 0.0 ? dx / span_x : 0.0;
        const double ny = span_y > 0.0 ? dy / span_y : 0.0;
        gesture.delta_x = wayland_round_to_i32(
            nx * (double)TACT_AXIS_FULL_SCALE);
        gesture.delta_y = wayland_round_to_i32(
            ny * (double)TACT_AXIS_FULL_SCALE);
    }
    if (gesture.kind == TACT_GESTURE_PINCH) {
        gesture.scale = wayland_round_to_i32(
            libinput_event_gesture_get_scale(ge) *
            (double)TACT_AXIS_FULL_SCALE);
        gesture.rotation = wayland_round_to_i32(
            libinput_event_gesture_get_angle_delta(ge) * 1000.0);
    }
    const tactus_submit_time time = wayland_time_usec(
        libinput_event_gesture_get_time_usec(ge));
    tactus_core_submit_gesture_timed(
        core, dev->token, &time, 0, &gesture);
}

static void wayland_handle_event(
    tact *core, wayland_state *st, struct libinput_event *event) {
    const enum libinput_event_type type = libinput_event_get_type(event);

    if (type == LIBINPUT_EVENT_DEVICE_ADDED) {
        wayland_register_device(core, st, libinput_event_get_device(event));
        return;
    }
    if (type == LIBINPUT_EVENT_DEVICE_REMOVED) {
        wayland_unregister_device(core, st, libinput_event_get_device(event));
        return;
    }

    struct libinput_device *native = libinput_event_get_device(event);
    wayland_device *dev = wayland_find_device(st, native);
    if (!dev || !dev->token) return;

    switch (type) {
        case LIBINPUT_EVENT_KEYBOARD_KEY: {
            struct libinput_event_keyboard *ke =
                libinput_event_get_keyboard_event(event);
            if (!ke) break;
            const uint32_t code = libinput_event_keyboard_get_key(ke);
            const int pressed =
                libinput_event_keyboard_get_key_state(ke) ==
                LIBINPUT_KEY_STATE_PRESSED;
            const uint32_t id =
                wayland_find_control_id(dev, EV_KEY, code);
            if (id == 0) break;
            const tactus_frame_entry entry = {
                .control_id = id,
                .value = pressed ? 1 : 0,
                .flags = 0,
            };
            const tactus_submit_time time = wayland_time_usec(
                libinput_event_keyboard_get_time_usec(ke));
            tactus_core_submit_frame_timed(
                core, dev->token, &time, 0, &entry, 1);
            break;
        }

        case LIBINPUT_EVENT_POINTER_MOTION: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const int32_t dx = wayland_round_to_i32(
                libinput_event_pointer_get_dx_unaccelerated(pe));
            const int32_t dy = wayland_round_to_i32(
                libinput_event_pointer_get_dy_unaccelerated(pe));
            const tactus_submit_time time = wayland_time_usec(
                libinput_event_pointer_get_time_usec(pe));
            wayland_emit_pointer_axes(core, dev, dx, dy, &time);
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
            uint32_t id = wayland_find_control_id(dev, EV_KEY, button);
            if (id == 0) {
                id = wayland_find_control_by_role(
                    dev, tactus_linux_button_to_role(button));
            }
            if (id == 0) break;
            const tactus_frame_entry entry = {
                .control_id = id,
                .value = pressed ? 1 : 0,
                .flags = 0,
            };
            const tactus_submit_time time = wayland_time_usec(
                libinput_event_pointer_get_time_usec(pe));
            tactus_core_submit_frame_timed(
                core, dev->token, &time, 0, &entry, 1);
            break;
        }

        case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const int32_t vertical = -wayland_round_to_i32(
                libinput_event_pointer_get_scroll_value_v120(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL));
            const int32_t horizontal = wayland_round_to_i32(
                libinput_event_pointer_get_scroll_value_v120(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL));
            const tactus_submit_time time = wayland_time_usec(
                libinput_event_pointer_get_time_usec(pe));
            wayland_emit_wheel(core, dev, horizontal, vertical, &time);
            break;
        }

        case LIBINPUT_EVENT_POINTER_SCROLL_FINGER:
        case LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const int32_t vertical = -wayland_round_to_i32(
                libinput_event_pointer_get_scroll_value(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL));
            const int32_t horizontal = wayland_round_to_i32(
                libinput_event_pointer_get_scroll_value(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL));
            const tactus_submit_time time = wayland_time_usec(
                libinput_event_pointer_get_time_usec(pe));
            wayland_emit_continuous_scroll(
                core, dev, horizontal, vertical, &time);
            break;
        }

        case LIBINPUT_EVENT_TOUCH_DOWN:
        case LIBINPUT_EVENT_TOUCH_UP:
        case LIBINPUT_EVENT_TOUCH_MOTION:
        case LIBINPUT_EVENT_TOUCH_CANCEL:
            wayland_handle_touch_event(core, dev, event, type);
            break;

        case LIBINPUT_EVENT_TOUCH_FRAME:
            break;

        case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
        case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
        case LIBINPUT_EVENT_GESTURE_SWIPE_END:
        case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
        case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
        case LIBINPUT_EVENT_GESTURE_PINCH_END:
        case LIBINPUT_EVENT_GESTURE_HOLD_BEGIN:
        case LIBINPUT_EVENT_GESTURE_HOLD_END:
            wayland_handle_gesture_event(core, dev, event, type);
            break;

        case LIBINPUT_EVENT_TABLET_TOOL_AXIS:
        case LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY:
        case LIBINPUT_EVENT_TABLET_TOOL_TIP:
        case LIBINPUT_EVENT_TABLET_TOOL_BUTTON:
            wayland_handle_tablet_event(core, dev, event, type);
            break;

        case LIBINPUT_EVENT_TABLET_PAD_BUTTON:
        case LIBINPUT_EVENT_TABLET_PAD_RING:
        case LIBINPUT_EVENT_TABLET_PAD_STRIP:
            wayland_handle_tablet_pad_event(core, dev, event, type);
            break;

        case LIBINPUT_EVENT_SWITCH_TOGGLE:
            wayland_handle_switch_event(core, dev, event);
            break;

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
    if (!st) return;
    wayland_free_devices(st);
    if (st->libinput) libinput_unref(st->libinput);
    if (st->udev) udev_unref(st->udev);
    if (st->wake_pipe[0] >= 0) close(st->wake_pipe[0]);
    if (st->wake_pipe[1] >= 0) close(st->wake_pipe[1]);
    free(st);
}

static int wayland_start(tact *core, char *err, size_t err_cap) {
    tactus_core_set_timestamp_hint(core, TACT_TIMESTAMP_KERNEL, 1000);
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

    /* assign_seat() succeeds even when every device fails to open (for
     * example due to /dev/input permissions). Dispatch once and register the
     * accepted devices before reporting ready. */
    if (libinput_dispatch(st->libinput) < 0) {
        snprintf(err, err_cap, "Wayland: libinput dispatch failed");
        core->backend = NULL;
        wayland_destroy_state(st);
        return -1;
    }
    struct libinput_event *initial_event;
    while ((initial_event = libinput_get_event(st->libinput)) != NULL) {
        wayland_handle_event(core, st, initial_event);
        libinput_event_destroy(initial_event);
    }
    if (st->device_count == 0) {
        snprintf(
            err, err_cap,
            "Wayland: no readable pointer/keyboard devices on seat %s "
            "(check /dev/input permissions)",
            seat);
        core->backend = NULL;
        wayland_destroy_state(st);
        return -1;
    }
    return 0;
}

static void wayland_stop(tact *core) {
    wayland_state *st = (wayland_state *)core->backend;
    if (!st) return;
    wayland_destroy_state(st);
    core->backend = NULL;
}

static void wayland_wake(tact *core) {
    wayland_state *st = (wayland_state *)core->backend;
    if (!st || st->wake_pipe[1] < 0) return;
    if (atomic_exchange_explicit(&st->wake_pending, 1, memory_order_acq_rel) != 0) {
        return;
    }
    const unsigned char byte = 1;
    while (write(st->wake_pipe[1], &byte, 1) < 0 && errno == EINTR) {}
}

static void wayland_flush(tact *core) {
    wayland_state *st = (wayland_state *)core->backend;
    if (!st || !st->libinput) return;
    if (libinput_dispatch(st->libinput) >= 0) {
        struct libinput_event *event;
        while ((event = libinput_get_event(st->libinput)) != NULL) {
            const enum libinput_event_type type =
                libinput_event_get_type(event);
            if (type == LIBINPUT_EVENT_DEVICE_ADDED ||
                type == LIBINPUT_EVENT_DEVICE_REMOVED ||
                type == LIBINPUT_EVENT_SWITCH_TOGGLE) {
                wayland_handle_event(core, st, event);
            }
            libinput_event_destroy(event);
        }
    }
    wayland_drain_wake(st);
}

static void wayland_wait(tact *core) {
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
            int discard = 0;
            while ((event = libinput_get_event(st->libinput)) != NULL) {
                if (!discard &&
                    (tactus_internal_stopping(core) ||
                     atomic_load_explicit(
                         &st->wake_pending, memory_order_acquire))) {
                    discard = 1;
                }
                if (!discard) wayland_handle_event(core, st, event);
                libinput_event_destroy(event);
            }
            return;
        }
        if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) return;
    }
}

static wayland_device *wayland_find_by_device_id(
    wayland_state *st, uint32_t device_id) {
    if (!st || device_id == 0) return NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        wayland_device *dev = &st->devices[i];
        if (dev->token && tactus_core_device_id(dev->token) == device_id) {
            return dev;
        }
    }
    return NULL;
}

static int wayland_write_event(
    wayland_device *dev, uint16_t type, uint16_t code, int32_t value) {
    if (!dev || dev->evdev_fd < 0 || !dev->evdev_writable) return -1;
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
        written = write(dev->evdev_fd, &ev, sizeof(ev));
    } while (written < 0 && errno == EINTR);
    if (written != (ssize_t)sizeof(ev)) return -1;
    do {
        written = write(dev->evdev_fd, &sync, sizeof(sync));
    } while (written < 0 && errno == EINTR);
    return written == (ssize_t)sizeof(sync) ? 0 : -1;
}

static int wayland_output_scalar(
    tact *core, uint32_t device_id, uint32_t output_id, int32_t value) {
    wayland_state *st = core ? (wayland_state *)core->backend : NULL;
    wayland_device *dev = wayland_find_by_device_id(st, device_id);
    if (!dev || output_id == 0 || output_id > dev->output_count) return -1;
    const wayland_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACT_OUTPUT_KIND_LED ||
        output->native_type != EV_LED) {
        return -1;
    }
    return wayland_write_event(
        dev, EV_LED, (uint16_t)output->native_code, value != 0 ? 1 : 0);
}

static int wayland_rumble(
    tact *core, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms) {
    wayland_state *st = core ? (wayland_state *)core->backend : NULL;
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
    if (duration_ms == 0 || (low <= 0 && high <= 0)) {
        if (!dev->ff_uploaded || dev->ff_effect_id < 0) return 0;
        if (wayland_write_event(dev, EV_FF,
                                (uint16_t)dev->ff_effect_id, 0) != 0) {
            return -1;
        }
        (void)ioctl(dev->evdev_fd, EVIOCRMFF, (int)dev->ff_effect_id);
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
    if (ioctl(dev->evdev_fd, EVIOCSFF, &effect) < 0) return -1;
    dev->ff_effect_id = effect.id;
    dev->ff_uploaded = 1;
    return wayland_write_event(dev, EV_FF, (uint16_t)effect.id, 1);
}

const tactus_backend_ops tactus_wayland_ops = {
    .name = "wayland-libinput",
    .flags = TACT_CAP_HOTPLUG | TACT_CAP_CONTACTS |
        TACT_CAP_GESTURES | TACT_CAP_OUTPUT,
    .start = wayland_start,
    .stop = wayland_stop,
    .wake = wayland_wake,
    .flush = wayland_flush,
    .wait = wayland_wait,
    .output_scalar = wayland_output_scalar,
    .rumble = wayland_rumble,
};
