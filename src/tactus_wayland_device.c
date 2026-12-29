/* SPDX-License-Identifier: MPL-2.0 */
/* Wayland device discovery, registration, and capability mapping. */
#include "tactus_wayland_internal.h"

int32_t wayland_round_to_i32(double value) {
    if (value >= 2147483647.0) return 2147483647;
    if (value <= -2147483648.0) return -2147483648;
    return (int32_t)(value >= 0.0 ? value + 0.5 : value - 0.5);
}

int wayland_bit_set(
    const uint8_t *bits, size_t bits_len, unsigned bit) {
    const size_t byte = bit / 8u;
    if (byte >= bits_len) return 0;
    return (bits[byte] >> (bit % 8u)) & 1u;
}

tact_control_role tactus_wayland_keycode_to_role(unsigned code) {
    return tactus_linux_keycode_to_role(code);
}

uint32_t wayland_find_control_id(
    const wayland_device *dev, uint32_t native_type, uint32_t native_code) {
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].native_type == native_type &&
            dev->controls[i].native_code == native_code) {
            return dev->controls[i].id;
        }
    }
    return 0;
}

uint32_t wayland_find_control_by_role(
    const wayland_device *dev, tact_control_role role) {
    if (role == TACT_ROLE_NONE) return 0;
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].role == role) return dev->controls[i].id;
    }
    return 0;
}

int wayland_add_control(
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

int wayland_add_output(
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

void wayland_free_device(wayland_device *dev) {
    if (dev->evdev_fd >= 0) close(dev->evdev_fd);
    free(dev->controls);
    free(dev->outputs);
    memset(dev, 0, sizeof(*dev));
    dev->evdev_fd = -1;
    dev->ff_effect_id = -1;
}

wayland_device *wayland_find_device(
    wayland_state *st, struct libinput_device *native) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i].native == native) return &st->devices[i];
    }
    return NULL;
}


void wayland_open_evdev_node(wayland_device *dev) {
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

const char *wayland_led_name(unsigned code) {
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

int wayland_collect_outputs(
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

int wayland_register_device(
    const tact_host *host, wayland_state *st,
    struct libinput_device *native) {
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
    dev.token = tactus_backend_register_device(host, &desc);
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

void wayland_unregister_device(
    const tact_host *host, wayland_state *st,
    struct libinput_device *native) {
    wayland_device *dev = wayland_find_device(st, native);
    if (!dev) return;
    const size_t index = (size_t)(dev - st->devices);
    if (dev->token) tactus_backend_unregister_device(host, dev->token);
    wayland_free_device(&st->devices[index]);
    st->device_count--;
    if (index != st->device_count) {
        st->devices[index] = st->devices[st->device_count];
    }
    memset(&st->devices[st->device_count], 0, sizeof(st->devices[0]));
}

void wayland_free_devices(wayland_state *st) {
    for (size_t i = 0; i < st->device_count; ++i) {
        wayland_free_device(&st->devices[i]);
    }
    free(st->devices);
    st->devices = NULL;
    st->device_count = 0;
    st->device_capacity = 0;
}
