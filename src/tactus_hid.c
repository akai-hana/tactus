/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Platform-independent HID usage mapping shared by HID transport backends.
 *
 * OS backends remain responsible for discovery, report parsing, event loops,
 * permissions, and native output transport.  This module owns the common
 * HID-to-Tactus interpretation: top-level device class, keyboard/consumer/
 * gamepad/pointer usages, and Generic Desktop axis roles.
 */
#include "tactus_internal.h"

#include <stddef.h>

#define TACTUS_HID_PAGE_GENERIC_DESKTOP 0x01u
#define TACTUS_HID_PAGE_KEYBOARD 0x07u
#define TACTUS_HID_PAGE_BUTTON 0x09u
#define TACTUS_HID_PAGE_CONSUMER 0x0Cu
#define TACTUS_HID_PAGE_DIGITIZER 0x0Du

#define TACTUS_HID_USAGE_GD_POINTER 0x01u
#define TACTUS_HID_USAGE_GD_MOUSE 0x02u
#define TACTUS_HID_USAGE_GD_JOYSTICK 0x04u
#define TACTUS_HID_USAGE_GD_GAMEPAD 0x05u
#define TACTUS_HID_USAGE_GD_KEYBOARD 0x06u
#define TACTUS_HID_USAGE_GD_KEYPAD 0x07u
#define TACTUS_HID_USAGE_GD_MULTIAXIS 0x08u
#define TACTUS_HID_USAGE_GD_SYSTEM_CONTROL 0x80u
#define TACTUS_HID_USAGE_GD_X 0x30u
#define TACTUS_HID_USAGE_GD_Y 0x31u
#define TACTUS_HID_USAGE_GD_Z 0x32u
#define TACTUS_HID_USAGE_GD_RX 0x33u
#define TACTUS_HID_USAGE_GD_RY 0x34u
#define TACTUS_HID_USAGE_GD_RZ 0x35u
#define TACTUS_HID_USAGE_GD_SLIDER 0x36u
#define TACTUS_HID_USAGE_GD_DIAL 0x37u
#define TACTUS_HID_USAGE_GD_WHEEL 0x38u

#define TACTUS_HID_USAGE_CONSUMER_CONTROL 0x01u
#define TACTUS_HID_USAGE_CONSUMER_AC_PAN 0x0238u

typedef struct tactus_hid_key_usage {
    tactus_control_role role;
    uint32_t usage;
} tactus_hid_key_usage;

/* Physical USB HID Keyboard/Keypad usages (layout-independent). */
static const tactus_hid_key_usage tactus_hid_key_usages[] = {
    { TACTUS_ROLE_KEY_A, 0x04u }, { TACTUS_ROLE_KEY_B, 0x05u },
    { TACTUS_ROLE_KEY_C, 0x06u }, { TACTUS_ROLE_KEY_D, 0x07u },
    { TACTUS_ROLE_KEY_E, 0x08u }, { TACTUS_ROLE_KEY_F, 0x09u },
    { TACTUS_ROLE_KEY_G, 0x0Au }, { TACTUS_ROLE_KEY_H, 0x0Bu },
    { TACTUS_ROLE_KEY_I, 0x0Cu }, { TACTUS_ROLE_KEY_J, 0x0Du },
    { TACTUS_ROLE_KEY_K, 0x0Eu }, { TACTUS_ROLE_KEY_L, 0x0Fu },
    { TACTUS_ROLE_KEY_M, 0x10u }, { TACTUS_ROLE_KEY_N, 0x11u },
    { TACTUS_ROLE_KEY_O, 0x12u }, { TACTUS_ROLE_KEY_P, 0x13u },
    { TACTUS_ROLE_KEY_Q, 0x14u }, { TACTUS_ROLE_KEY_R, 0x15u },
    { TACTUS_ROLE_KEY_S, 0x16u }, { TACTUS_ROLE_KEY_T, 0x17u },
    { TACTUS_ROLE_KEY_U, 0x18u }, { TACTUS_ROLE_KEY_V, 0x19u },
    { TACTUS_ROLE_KEY_W, 0x1Au }, { TACTUS_ROLE_KEY_X, 0x1Bu },
    { TACTUS_ROLE_KEY_Y, 0x1Cu }, { TACTUS_ROLE_KEY_Z, 0x1Du },
    { TACTUS_ROLE_KEY_1, 0x1Eu }, { TACTUS_ROLE_KEY_2, 0x1Fu },
    { TACTUS_ROLE_KEY_3, 0x20u }, { TACTUS_ROLE_KEY_4, 0x21u },
    { TACTUS_ROLE_KEY_5, 0x22u }, { TACTUS_ROLE_KEY_6, 0x23u },
    { TACTUS_ROLE_KEY_7, 0x24u }, { TACTUS_ROLE_KEY_8, 0x25u },
    { TACTUS_ROLE_KEY_9, 0x26u }, { TACTUS_ROLE_KEY_0, 0x27u },
    { TACTUS_ROLE_KEY_ENTER, 0x28u },
    { TACTUS_ROLE_KEY_ESCAPE, 0x29u },
    { TACTUS_ROLE_KEY_BACKSPACE, 0x2Au },
    { TACTUS_ROLE_KEY_TAB, 0x2Bu },
    { TACTUS_ROLE_KEY_SPACE, 0x2Cu },
    { TACTUS_ROLE_KEY_MINUS, 0x2Du },
    { TACTUS_ROLE_KEY_EQUAL, 0x2Eu },
    { TACTUS_ROLE_KEY_LEFT_BRACKET, 0x2Fu },
    { TACTUS_ROLE_KEY_RIGHT_BRACKET, 0x30u },
    { TACTUS_ROLE_KEY_BACKSLASH, 0x31u },
    { TACTUS_ROLE_KEY_SEMICOLON, 0x33u },
    { TACTUS_ROLE_KEY_APOSTROPHE, 0x34u },
    { TACTUS_ROLE_KEY_GRAVE, 0x35u },
    { TACTUS_ROLE_KEY_COMMA, 0x36u },
    { TACTUS_ROLE_KEY_PERIOD, 0x37u },
    { TACTUS_ROLE_KEY_SLASH, 0x38u },
    { TACTUS_ROLE_KEY_CAPS_LOCK, 0x39u },
    { TACTUS_ROLE_KEY_F1, 0x3Au }, { TACTUS_ROLE_KEY_F2, 0x3Bu },
    { TACTUS_ROLE_KEY_F3, 0x3Cu }, { TACTUS_ROLE_KEY_F4, 0x3Du },
    { TACTUS_ROLE_KEY_F5, 0x3Eu }, { TACTUS_ROLE_KEY_F6, 0x3Fu },
    { TACTUS_ROLE_KEY_F7, 0x40u }, { TACTUS_ROLE_KEY_F8, 0x41u },
    { TACTUS_ROLE_KEY_F9, 0x42u }, { TACTUS_ROLE_KEY_F10, 0x43u },
    { TACTUS_ROLE_KEY_F11, 0x44u }, { TACTUS_ROLE_KEY_F12, 0x45u },
    { TACTUS_ROLE_KEY_PRINT_SCREEN, 0x46u },
    { TACTUS_ROLE_KEY_SCROLL_LOCK, 0x47u },
    { TACTUS_ROLE_KEY_PAUSE, 0x48u },
    { TACTUS_ROLE_KEY_INSERT, 0x49u },
    { TACTUS_ROLE_KEY_HOME, 0x4Au },
    { TACTUS_ROLE_KEY_PAGE_UP, 0x4Bu },
    { TACTUS_ROLE_KEY_DELETE, 0x4Cu },
    { TACTUS_ROLE_KEY_END, 0x4Du },
    { TACTUS_ROLE_KEY_PAGE_DOWN, 0x4Eu },
    { TACTUS_ROLE_KEY_RIGHT, 0x4Fu },
    { TACTUS_ROLE_KEY_LEFT, 0x50u },
    { TACTUS_ROLE_KEY_DOWN, 0x51u },
    { TACTUS_ROLE_KEY_UP, 0x52u },
    { TACTUS_ROLE_KEY_NUM_LOCK, 0x53u },
    { TACTUS_ROLE_KEY_KP_DIVIDE, 0x54u },
    { TACTUS_ROLE_KEY_KP_MULTIPLY, 0x55u },
    { TACTUS_ROLE_KEY_KP_SUBTRACT, 0x56u },
    { TACTUS_ROLE_KEY_KP_ADD, 0x57u },
    { TACTUS_ROLE_KEY_KP_ENTER, 0x58u },
    { TACTUS_ROLE_KEY_KP_1, 0x59u },
    { TACTUS_ROLE_KEY_KP_2, 0x5Au },
    { TACTUS_ROLE_KEY_KP_3, 0x5Bu },
    { TACTUS_ROLE_KEY_KP_4, 0x5Cu },
    { TACTUS_ROLE_KEY_KP_5, 0x5Du },
    { TACTUS_ROLE_KEY_KP_6, 0x5Eu },
    { TACTUS_ROLE_KEY_KP_7, 0x5Fu },
    { TACTUS_ROLE_KEY_KP_8, 0x60u },
    { TACTUS_ROLE_KEY_KP_9, 0x61u },
    { TACTUS_ROLE_KEY_KP_0, 0x62u },
    { TACTUS_ROLE_KEY_KP_DECIMAL, 0x63u },
    { TACTUS_ROLE_KEY_MENU, 0x65u },
    { TACTUS_ROLE_KEY_LEFT_CONTROL, 0xE0u },
    { TACTUS_ROLE_KEY_LEFT_SHIFT, 0xE1u },
    { TACTUS_ROLE_KEY_LEFT_ALT, 0xE2u },
    { TACTUS_ROLE_KEY_LEFT_SUPER, 0xE3u },
    { TACTUS_ROLE_KEY_RIGHT_CONTROL, 0xE4u },
    { TACTUS_ROLE_KEY_RIGHT_SHIFT, 0xE5u },
    { TACTUS_ROLE_KEY_RIGHT_ALT, 0xE6u },
    { TACTUS_ROLE_KEY_RIGHT_SUPER, 0xE7u },
};

uint32_t tactus_hid_device_class(uint32_t page, uint32_t usage) {
    if (page == TACTUS_HID_PAGE_GENERIC_DESKTOP) {
        switch (usage) {
            case TACTUS_HID_USAGE_GD_POINTER:
            case TACTUS_HID_USAGE_GD_MOUSE:
                return TACTUS_DEVICE_CLASS_POINTER;
            case TACTUS_HID_USAGE_GD_JOYSTICK:
                return TACTUS_DEVICE_CLASS_JOYSTICK;
            case TACTUS_HID_USAGE_GD_GAMEPAD:
                return TACTUS_DEVICE_CLASS_GAMEPAD;
            case TACTUS_HID_USAGE_GD_KEYBOARD:
            case TACTUS_HID_USAGE_GD_KEYPAD:
                return TACTUS_DEVICE_CLASS_KEYBOARD;
            case TACTUS_HID_USAGE_GD_MULTIAXIS:
                return TACTUS_DEVICE_CLASS_MULTI_AXIS;
            case TACTUS_HID_USAGE_GD_SYSTEM_CONTROL:
                return TACTUS_DEVICE_CLASS_OTHER;
            default:
                return 0;
        }
    }
    if (page == TACTUS_HID_PAGE_CONSUMER &&
        usage == TACTUS_HID_USAGE_CONSUMER_CONTROL) {
        return TACTUS_DEVICE_CLASS_MEDIA;
    }
    if (page == TACTUS_HID_PAGE_DIGITIZER) {
        switch (usage) {
            case 0x01u: /* Digitizer */
            case 0x02u: /* Pen */
            case 0x04u: /* Touch Screen */
            case 0x05u: /* Touch Pad */
            case 0x20u: /* Stylus */
            case 0x21u: /* Puck */
            case 0x22u: /* Finger */
                return TACTUS_DEVICE_CLASS_TABLET;
            default:
                return 0;
        }
    }
    return 0;
}

tactus_control_role tactus_hid_keyboard_usage_to_role(uint32_t usage) {
    if (usage == 0x64u) return TACTUS_ROLE_KEY_BACKSLASH;
    for (size_t i = 0;
         i < sizeof(tactus_hid_key_usages) /
                 sizeof(tactus_hid_key_usages[0]);
         ++i) {
        if (tactus_hid_key_usages[i].usage == usage) {
            return tactus_hid_key_usages[i].role;
        }
    }
    return TACTUS_ROLE_NONE;
}

uint32_t tactus_hid_keyboard_role_to_usage(tactus_control_role role) {
    for (size_t i = 0;
         i < sizeof(tactus_hid_key_usages) /
                 sizeof(tactus_hid_key_usages[0]);
         ++i) {
        if (tactus_hid_key_usages[i].role == role) {
            return tactus_hid_key_usages[i].usage;
        }
    }
    return 0;
}

tactus_control_role tactus_hid_consumer_usage_to_role(uint32_t usage) {
    switch (usage) {
        case 0xCDu: return TACTUS_ROLE_MEDIA_PLAY_PAUSE;
        case 0xB7u: return TACTUS_ROLE_MEDIA_STOP;
        case 0xB5u: return TACTUS_ROLE_MEDIA_NEXT;
        case 0xB6u: return TACTUS_ROLE_MEDIA_PREVIOUS;
        case 0xE9u: return TACTUS_ROLE_MEDIA_VOLUME_UP;
        case 0xEAu: return TACTUS_ROLE_MEDIA_VOLUME_DOWN;
        case 0xE2u: return TACTUS_ROLE_MEDIA_MUTE;
        default: return TACTUS_ROLE_NONE;
    }
}

tactus_control_role tactus_hid_gamepad_button_to_role(uint32_t usage) {
    switch (usage) {
        case 1: return TACTUS_ROLE_GAMEPAD_SOUTH;
        case 2: return TACTUS_ROLE_GAMEPAD_EAST;
        case 3: return TACTUS_ROLE_GAMEPAD_WEST;
        case 4: return TACTUS_ROLE_GAMEPAD_NORTH;
        case 5: return TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER;
        case 6: return TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER;
        case 7: return TACTUS_ROLE_GAMEPAD_SELECT;
        case 8: return TACTUS_ROLE_GAMEPAD_START;
        case 9: return TACTUS_ROLE_GAMEPAD_HOME;
        case 10: return TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON;
        case 11: return TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON;
        default: return TACTUS_ROLE_NONE;
    }
}

tactus_control_role tactus_hid_pointer_button_to_role(uint32_t usage) {
    switch (usage) {
        case 1: return TACTUS_ROLE_POINTER_BUTTON_LEFT;
        case 2: return TACTUS_ROLE_POINTER_BUTTON_RIGHT;
        case 3: return TACTUS_ROLE_POINTER_BUTTON_MIDDLE;
        case 4: return TACTUS_ROLE_POINTER_BUTTON_BACK;
        case 5: return TACTUS_ROLE_POINTER_BUTTON_FORWARD;
        default: return TACTUS_ROLE_NONE;
    }
}

tactus_control_role tactus_hid_control_role(
    uint32_t class_flags, uint32_t page, uint32_t usage, int axis) {
    if (page == TACTUS_HID_PAGE_KEYBOARD) {
        return tactus_hid_keyboard_usage_to_role(usage);
    }
    if (page == TACTUS_HID_PAGE_BUTTON) {
        if ((class_flags & TACTUS_DEVICE_CLASS_POINTER) != 0) {
            return tactus_hid_pointer_button_to_role(usage);
        }
        if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0) {
            return tactus_hid_gamepad_button_to_role(usage);
        }
        return TACTUS_ROLE_NONE;
    }
    if (page == TACTUS_HID_PAGE_CONSUMER) {
        if (usage == TACTUS_HID_USAGE_CONSUMER_AC_PAN) {
            return axis ? TACTUS_ROLE_WHEEL_X : TACTUS_ROLE_NONE;
        }
        return tactus_hid_consumer_usage_to_role(usage);
    }
    if (page == TACTUS_HID_PAGE_GENERIC_DESKTOP) {
        if ((class_flags & TACTUS_DEVICE_CLASS_POINTER) != 0) {
            if (usage == TACTUS_HID_USAGE_GD_X) return TACTUS_ROLE_POINTER_X;
            if (usage == TACTUS_HID_USAGE_GD_Y) return TACTUS_ROLE_POINTER_Y;
            if (usage == TACTUS_HID_USAGE_GD_WHEEL) {
                return TACTUS_ROLE_WHEEL_Y;
            }
        }
        if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0) {
            if (!axis) return TACTUS_ROLE_NONE;
            switch (usage) {
                case TACTUS_HID_USAGE_GD_X:
                    return TACTUS_ROLE_GAMEPAD_LEFT_STICK_X;
                case TACTUS_HID_USAGE_GD_Y:
                    return TACTUS_ROLE_GAMEPAD_LEFT_STICK_Y;
                case TACTUS_HID_USAGE_GD_RX:
                    return TACTUS_ROLE_GAMEPAD_RIGHT_STICK_X;
                case TACTUS_HID_USAGE_GD_RY:
                    return TACTUS_ROLE_GAMEPAD_RIGHT_STICK_Y;
                case TACTUS_HID_USAGE_GD_Z:
                    return TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER;
                case TACTUS_HID_USAGE_GD_RZ:
                    return TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER;
                default:
                    break;
            }
        }
        if ((class_flags & (TACTUS_DEVICE_CLASS_JOYSTICK |
                            TACTUS_DEVICE_CLASS_MULTI_AXIS)) != 0) {
            switch (usage) {
                case TACTUS_HID_USAGE_GD_X: return TACTUS_ROLE_JOYSTICK_X;
                case TACTUS_HID_USAGE_GD_Y: return TACTUS_ROLE_JOYSTICK_Y;
                case TACTUS_HID_USAGE_GD_Z: return TACTUS_ROLE_JOYSTICK_Z;
                case TACTUS_HID_USAGE_GD_RX: return TACTUS_ROLE_JOYSTICK_RX;
                case TACTUS_HID_USAGE_GD_RY: return TACTUS_ROLE_JOYSTICK_RY;
                case TACTUS_HID_USAGE_GD_RZ: return TACTUS_ROLE_JOYSTICK_RZ;
                case TACTUS_HID_USAGE_GD_SLIDER:
                    return TACTUS_ROLE_JOYSTICK_SLIDER;
                case TACTUS_HID_USAGE_GD_DIAL:
                    return TACTUS_ROLE_JOYSTICK_DIAL;
                case TACTUS_HID_USAGE_GD_WHEEL:
                    return TACTUS_ROLE_JOYSTICK_WHEEL;
                default: break;
            }
        }
        return TACTUS_ROLE_NONE;
    }
    return TACTUS_ROLE_NONE;
}
