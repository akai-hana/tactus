/* SPDX-License-Identifier: MPL-2.0 */
/* Linux evdev key and button mapping helpers. */
#include "tactus_evdev_internal.h"

int evdev_bit_set(const uint8_t *bits, size_t bits_len, unsigned bit) {
    const size_t byte = bit / 8u;
    if (byte >= bits_len) return 0;
    return (bits[byte] >> (bit % 8u)) & 1u;
}

int evdev_any_bits(const uint8_t *bits, size_t bits_len) {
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

int evdev_hat_code(unsigned code, unsigned *hat, int *is_y) {
    if (code < ABS_HAT0X || code > ABS_HAT3Y) return 0;
    *hat = (code - ABS_HAT0X) / 2u;
    *is_y = (int)((code - ABS_HAT0X) & 1u);
    return *hat < EVDEV_MAX_HATS;
}

int evdev_is_mt_abs(unsigned code) {
    return code >= ABS_MT_SLOT && code <= ABS_MT_TOOL_Y;
}

int evdev_skip_key(unsigned code) {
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


enum evdev_key_category evdev_key_kind(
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

uint32_t evdev_abs_hid_usage(unsigned code) {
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

tact_control_role evdev_abs_role(unsigned code, int gamepad,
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
