/* SPDX-License-Identifier: MPL-2.0 */
/* Windows raw scan-code and HID key mapping helpers. */
#include "tactus_win32_internal.h"

tact_control_role tactus_win32_mouse_button_to_role(unsigned flag) {
    switch (flag) {
        case RI_MOUSE_LEFT_BUTTON_DOWN:
        case RI_MOUSE_LEFT_BUTTON_UP:
            return TACT_ROLE_POINTER_BUTTON_LEFT;
        case RI_MOUSE_RIGHT_BUTTON_DOWN:
        case RI_MOUSE_RIGHT_BUTTON_UP:
            return TACT_ROLE_POINTER_BUTTON_RIGHT;
        case RI_MOUSE_MIDDLE_BUTTON_DOWN:
        case RI_MOUSE_MIDDLE_BUTTON_UP:
            return TACT_ROLE_POINTER_BUTTON_MIDDLE;
        case RI_MOUSE_BUTTON_4_DOWN:
        case RI_MOUSE_BUTTON_4_UP:
            return TACT_ROLE_POINTER_BUTTON_BACK;
        case RI_MOUSE_BUTTON_5_DOWN:
        case RI_MOUSE_BUTTON_5_UP:
            return TACT_ROLE_POINTER_BUTTON_FORWARD;
        default:
            return TACT_ROLE_NONE;
    }
}

tact_control_role win32_vkey_to_role(unsigned vkey) {
    if (vkey >= 'A' && vkey <= 'Z') {
        return (tact_control_role)(TACT_ROLE_KEY_A + (vkey - 'A'));
    }
    if (vkey >= '0' && vkey <= '9') {
        return (tact_control_role)(TACT_ROLE_KEY_0 + (vkey - '0'));
    }
    if (vkey >= VK_F1 && vkey <= VK_F12) {
        return (tact_control_role)(TACT_ROLE_KEY_F1 + (vkey - VK_F1));
    }

    switch (vkey) {
        case VK_ESCAPE: return TACT_ROLE_KEY_ESCAPE;
        case VK_TAB: return TACT_ROLE_KEY_TAB;
        case VK_CAPITAL: return TACT_ROLE_KEY_CAPS_LOCK;
        case VK_BACK: return TACT_ROLE_KEY_BACKSPACE;
        case VK_RETURN: return TACT_ROLE_KEY_ENTER;
        case VK_SPACE: return TACT_ROLE_KEY_SPACE;

        case VK_LSHIFT: case VK_SHIFT: return TACT_ROLE_KEY_LEFT_SHIFT;
        case VK_RSHIFT: return TACT_ROLE_KEY_RIGHT_SHIFT;
        case VK_LCONTROL: case VK_CONTROL: return TACT_ROLE_KEY_LEFT_CONTROL;
        case VK_RCONTROL: return TACT_ROLE_KEY_RIGHT_CONTROL;
        case VK_LMENU: case VK_MENU: return TACT_ROLE_KEY_LEFT_ALT;
        case VK_RMENU: return TACT_ROLE_KEY_RIGHT_ALT;
        case VK_LWIN: return TACT_ROLE_KEY_LEFT_SUPER;
        case VK_RWIN: return TACT_ROLE_KEY_RIGHT_SUPER;

        case VK_OEM_MINUS: return TACT_ROLE_KEY_MINUS;
        case VK_OEM_PLUS: return TACT_ROLE_KEY_EQUAL;
        case VK_OEM_4: return TACT_ROLE_KEY_LEFT_BRACKET;
        case VK_OEM_6: return TACT_ROLE_KEY_RIGHT_BRACKET;
        case VK_OEM_5: return TACT_ROLE_KEY_BACKSLASH;
        case VK_OEM_102: return TACT_ROLE_KEY_BACKSLASH;
        case VK_OEM_1: return TACT_ROLE_KEY_SEMICOLON;
        case VK_OEM_7: return TACT_ROLE_KEY_APOSTROPHE;
        case VK_OEM_3: return TACT_ROLE_KEY_GRAVE;
        case VK_OEM_COMMA: return TACT_ROLE_KEY_COMMA;
        case VK_OEM_PERIOD: return TACT_ROLE_KEY_PERIOD;
        case VK_OEM_2: return TACT_ROLE_KEY_SLASH;

        case VK_INSERT: return TACT_ROLE_KEY_INSERT;
        case VK_DELETE: return TACT_ROLE_KEY_DELETE;
        case VK_HOME: return TACT_ROLE_KEY_HOME;
        case VK_END: return TACT_ROLE_KEY_END;
        case VK_PRIOR: return TACT_ROLE_KEY_PAGE_UP;
        case VK_NEXT: return TACT_ROLE_KEY_PAGE_DOWN;
        case VK_UP: return TACT_ROLE_KEY_UP;
        case VK_DOWN: return TACT_ROLE_KEY_DOWN;
        case VK_LEFT: return TACT_ROLE_KEY_LEFT;
        case VK_RIGHT: return TACT_ROLE_KEY_RIGHT;

        case VK_NUMPAD0: return TACT_ROLE_KEY_KP_0;
        case VK_NUMPAD1: return TACT_ROLE_KEY_KP_1;
        case VK_NUMPAD2: return TACT_ROLE_KEY_KP_2;
        case VK_NUMPAD3: return TACT_ROLE_KEY_KP_3;
        case VK_NUMPAD4: return TACT_ROLE_KEY_KP_4;
        case VK_NUMPAD5: return TACT_ROLE_KEY_KP_5;
        case VK_NUMPAD6: return TACT_ROLE_KEY_KP_6;
        case VK_NUMPAD7: return TACT_ROLE_KEY_KP_7;
        case VK_NUMPAD8: return TACT_ROLE_KEY_KP_8;
        case VK_NUMPAD9: return TACT_ROLE_KEY_KP_9;
        case VK_DECIMAL: return TACT_ROLE_KEY_KP_DECIMAL;
        case VK_DIVIDE: return TACT_ROLE_KEY_KP_DIVIDE;
        case VK_MULTIPLY: return TACT_ROLE_KEY_KP_MULTIPLY;
        case VK_SUBTRACT: return TACT_ROLE_KEY_KP_SUBTRACT;
        case VK_ADD: return TACT_ROLE_KEY_KP_ADD;
        case VK_NUMLOCK: return TACT_ROLE_KEY_NUM_LOCK;

        case VK_SNAPSHOT: return TACT_ROLE_KEY_PRINT_SCREEN;
        case VK_SCROLL: return TACT_ROLE_KEY_SCROLL_LOCK;
        case VK_PAUSE: return TACT_ROLE_KEY_PAUSE;
        case VK_APPS: return TACT_ROLE_KEY_MENU;

        case VK_MEDIA_NEXT_TRACK: return TACT_ROLE_MEDIA_NEXT;
        case VK_MEDIA_PREV_TRACK: return TACT_ROLE_MEDIA_PREVIOUS;
        case VK_MEDIA_STOP: return TACT_ROLE_MEDIA_STOP;
        case VK_MEDIA_PLAY_PAUSE: return TACT_ROLE_MEDIA_PLAY_PAUSE;
        case VK_VOLUME_MUTE: return TACT_ROLE_MEDIA_MUTE;
        case VK_VOLUME_UP: return TACT_ROLE_MEDIA_VOLUME_UP;
        case VK_VOLUME_DOWN: return TACT_ROLE_MEDIA_VOLUME_DOWN;
        default: return TACT_ROLE_NONE;
    }
}

tact_control_role tactus_win32_raw_key_role(
    unsigned vkey, unsigned make_code, unsigned flags) {
    const int extended = (flags & RI_KEY_E0) != 0;

    /* Numpad Enter is the extended form of VK_RETURN. */
    if (vkey == VK_RETURN) {
        return extended ? TACT_ROLE_KEY_KP_ENTER : TACT_ROLE_KEY_ENTER;
    }

    /* Numpad keys share scan codes with navigation keys when Num Lock is off;
     * navigation keys carry the E0 prefix and fall through to VKey mapping. */
    if (!extended) {
        switch (make_code) {
            case 0x52: return TACT_ROLE_KEY_KP_0;
            case 0x4F: return TACT_ROLE_KEY_KP_1;
            case 0x50: return TACT_ROLE_KEY_KP_2;
            case 0x51: return TACT_ROLE_KEY_KP_3;
            case 0x4B: return TACT_ROLE_KEY_KP_4;
            case 0x4C: return TACT_ROLE_KEY_KP_5;
            case 0x4D: return TACT_ROLE_KEY_KP_6;
            case 0x47: return TACT_ROLE_KEY_KP_7;
            case 0x48: return TACT_ROLE_KEY_KP_8;
            case 0x49: return TACT_ROLE_KEY_KP_9;
            case 0x53: return TACT_ROLE_KEY_KP_DECIMAL;
            case 0x37: return TACT_ROLE_KEY_KP_MULTIPLY;
            case 0x4A: return TACT_ROLE_KEY_KP_SUBTRACT;
            case 0x4E: return TACT_ROLE_KEY_KP_ADD;
            default: break;
        }
    } else if (make_code == 0x35) {
        return TACT_ROLE_KEY_KP_DIVIDE;
    }

    switch (vkey) {
        case VK_SHIFT:
            return make_code == 0x36
                ? TACT_ROLE_KEY_RIGHT_SHIFT
                : TACT_ROLE_KEY_LEFT_SHIFT;
        case VK_CONTROL:
            return extended
                ? TACT_ROLE_KEY_RIGHT_CONTROL
                : TACT_ROLE_KEY_LEFT_CONTROL;
        case VK_MENU:
            return extended
                ? TACT_ROLE_KEY_RIGHT_ALT
                : TACT_ROLE_KEY_LEFT_ALT;
        default:
            return win32_vkey_to_role(vkey);
    }
}

/* ------------------------------------------------------------------------- */
/* HID usage mapping and device classification.                              */

uint32_t win32_role_to_hid_keyboard_usage(tact_control_role role) {
    return tactus_hid_keyboard_role_to_usage(role);
}

tact_control_role win32_hid_consumer_usage_to_role(uint32_t usage) {
    return tactus_hid_consumer_usage_to_role(usage);
}

tact_control_role win32_hid_button_role(
    uint32_t class_flags, uint32_t usage_page, uint32_t usage) {
    return tactus_hid_control_role(class_flags, usage_page, usage, 0);
}

uint32_t win32_hid_top_level_class(USAGE page, USAGE usage) {
    return tactus_hid_device_class(page, usage);
}

const char *win32_hid_class_label(uint32_t class_flags) {
    if ((class_flags & TACT_DEVICE_CLASS_GAMEPAD) != 0)
        return "Windows HID Gamepad";
    if ((class_flags & TACT_DEVICE_CLASS_JOYSTICK) != 0)
        return "Windows HID Joystick";
    if ((class_flags & TACT_DEVICE_CLASS_MULTI_AXIS) != 0)
        return "Windows HID Multi-Axis Device";
    if ((class_flags & TACT_DEVICE_CLASS_TABLET) != 0)
        return "Windows HID Tablet";
    if ((class_flags & TACT_DEVICE_CLASS_MEDIA) != 0)
        return "Windows HID Media Controls";
    if ((class_flags & TACT_DEVICE_CLASS_KEYBOARD) != 0)
        return "Windows HID Keypad";
    return "Windows HID Device";
}

tact_control_role win32_hid_axis_role(
    uint32_t class_flags, uint32_t usage_page, uint32_t usage) {
    return tactus_hid_control_role(class_flags, usage_page, usage, 1);
}

int win32_hid_is_generic_axis(uint32_t usage) {
    return usage >= WIN32_GD_X && usage <= WIN32_GD_WHEEL;
}

int win32_hid_is_digitizer_axis(uint32_t usage) {
    switch (usage) {
        case 0x30u: /* Tip Pressure */
        case 0x31u: /* Barrel Pressure */
        case 0x3Du: /* X Tilt */
        case 0x3Eu: /* Y Tilt */
        case 0x3Fu: /* Azimuth */
        case 0x40u: /* Altitude */
        case 0x41u: /* Twist */
            return 1;
        default: return 0;
    }
}

int win32_hid_is_digitizer_button(uint32_t usage) {
    switch (usage) {
        case WIN32_DIGITIZER_IN_RANGE:
        case WIN32_DIGITIZER_TIP_SWITCH:
        case 0x43u: /* Secondary Tip Switch */
        case WIN32_DIGITIZER_BARREL_SWITCH:
        case 0x45u: /* Eraser */
        case 0x46u: /* Tablet Pick */
            return 1;
        default: return 0;
    }
}
