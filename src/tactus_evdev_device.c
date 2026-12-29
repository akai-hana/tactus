/* SPDX-License-Identifier: MPL-2.0 */
/* Linux evdev device discovery, registration, and state mapping. */
#include "tactus_evdev_internal.h"


void evdev_free_descs(tactus_control_desc *descs, size_t count) {
    if (!descs) return;
    for (size_t i = 0; i < count; ++i) {
        free((char *)descs[i].name);
        free((char *)descs[i].unit);
    }
    free(descs);
}

int evdev_register_device(
    const tact_host *host, evdev_device *dev) {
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
    dev->token = tactus_backend_register_device(host, &desc);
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

int evdev_open_device(
    const tact_host *host, const char *path, evdev_device *out) {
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
        tactus_backend_append_diagnostic(host, note);
    }
    if (evdev_register_device(host, out) != 0) {
        evdev_free_device(out);
        return -1;
    }
    return 0;
}
