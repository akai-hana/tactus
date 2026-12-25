/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Windows Raw Input backend.
 *
 * Runs on the input thread: creates a message-only window, registers standard
 * raw mouse/keyboard plus HID top-level collections with
 * RIDEV_INPUTSINK | RIDEV_DEVNOTIFY, and waits on a wake event plus the thread
 * message queue. Standard raw mouse/keyboard reports are mapped to canonical
 * pointer/keyboard controls. Other HID collections are enumerated from
 * GetRawInputDeviceList/GetRawInputDeviceInfo, parsed with the Windows HID
 * parser (HidP_*), and exposed as one canonical device per raw HID collection
 * path. Device paths are deduplicated, unopenable/unparseable HID devices are
 * skipped locally, and WM_INPUT_DEVICE_CHANGE drives hotplug add/remove.
 *
 * Keyboard identity is physical (VKey + scan code for standard raw keyboard
 * reports, HID keyboard usages for HID keyboard collections) and independent
 * of active layout text. Focus/capture gating and synthetic neutralization
 * belong to the core. Raw Input cannot query current HID report state, so the
 * backend does not advertise TACTUS_CAP_STATE_QUERY; capture-entry flush
 * discards stale reports and clears cached report deltas so the next report
 * resynchronizes live state naturally.
 *
 * Coverage limits are documented here rather than claimed at runtime:
 *   - Raw Input HID covers HID-exposed controls, not arbitrary vendor
 *     protocols or XInput-only controllers (which need an optional XInput/WinRT
 *     adapter).
 *   - Touch/pen contact models are deferred to the touch phase; digitizer/pen
 *     collections are registered for generic pen controls where Windows exposes
 *     them through Raw Input, and touch screens/pads are deliberately not
 *     registered as ordinary axes.
 *   - HID does not define portable lid/tablet-mode switch usages; system
 *     switch/control collections are exposed as generic controls rather than
 *     inventing switch roles.
 *   - Standard Raw Input mouse/keyboard reports are grouped into one canonical
 *     pointer and one keyboard device because standard raw reports do not
 *     provide a consistent per-device registration path.
 */
#define WIN32_LEAN_AND_MEAN
#include "tactus_internal.h"

#include <windows.h>
#include <hidusage.h>
#include <hidsdi.h>
#include <hidpi.h>

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    WIN32_NATIVE_MOUSE = 1,
    WIN32_NATIVE_KEYBOARD = 2,
    WIN32_NATIVE_HID = 3
};

enum {
    WIN32_PTR_X = 1,
    WIN32_PTR_Y = 2,
    WIN32_PTR_WHEEL_X = 3,
    WIN32_PTR_WHEEL_Y = 4,
    WIN32_PTR_BUTTON_LEFT = 5,
    WIN32_PTR_BUTTON_RIGHT = 6,
    WIN32_PTR_BUTTON_MIDDLE = 7,
    WIN32_PTR_BUTTON_BACK = 8,
    WIN32_PTR_BUTTON_FORWARD = 9
};

#define WIN32_MAX_HID_CAPS 4096u
#define WIN32_MAX_HID_CONTROLS 1024u
#define WIN32_MAX_HID_GROUPS 256u
#define WIN32_MAX_USAGES 4096u

#define WIN32_HID_PAGE_GENERIC 0x01u
#define WIN32_HID_PAGE_KEYBOARD 0x07u
#define WIN32_HID_PAGE_BUTTON 0x09u
#define WIN32_HID_PAGE_CONSUMER 0x0Cu
#define WIN32_HID_PAGE_DIGITIZER 0x0Du

#define WIN32_GD_POINTER 0x01u
#define WIN32_GD_MOUSE 0x02u
#define WIN32_GD_JOYSTICK 0x04u
#define WIN32_GD_GAMEPAD 0x05u
#define WIN32_GD_KEYBOARD 0x06u
#define WIN32_GD_KEYPAD 0x07u
#define WIN32_GD_MULTIAXIS 0x08u
#define WIN32_GD_SYSTEM_CONTROL 0x80u
#define WIN32_GD_X 0x30u
#define WIN32_GD_Y 0x31u
#define WIN32_GD_Z 0x32u
#define WIN32_GD_RX 0x33u
#define WIN32_GD_RY 0x34u
#define WIN32_GD_RZ 0x35u
#define WIN32_GD_SLIDER 0x36u
#define WIN32_GD_DIAL 0x37u
#define WIN32_GD_WHEEL 0x38u
#define WIN32_GD_HAT_SWITCH 0x39u
#define WIN32_GD_DPAD_UP 0x90u
#define WIN32_GD_DPAD_DOWN 0x91u
#define WIN32_GD_DPAD_RIGHT 0x92u
#define WIN32_GD_DPAD_LEFT 0x93u

#define WIN32_CONSUMER_CONTROL 0x01u
#define WIN32_CONSUMER_AC_PAN 0x0238u
#define WIN32_CONSUMER_NEXT 0xB5u
#define WIN32_CONSUMER_PREVIOUS 0xB6u
#define WIN32_CONSUMER_STOP 0xB7u
#define WIN32_CONSUMER_PLAY_PAUSE 0xCDu
#define WIN32_CONSUMER_MUTE 0xE2u
#define WIN32_CONSUMER_VOLUME_UP 0xE9u
#define WIN32_CONSUMER_VOLUME_DOWN 0xEAu

#define WIN32_DIGITIZER_PEN 0x02u
#define WIN32_DIGITIZER_IN_RANGE 0x32u
#define WIN32_DIGITIZER_TIP_SWITCH 0x42u
#define WIN32_DIGITIZER_BARREL_SWITCH 0x44u

typedef struct win32_hid_control {
    uint32_t id;
    uint32_t native_type;
    uint32_t native_code;
    uint32_t usage_page;
    uint32_t usage;
    tactus_control_kind kind;
    uint32_t flags;
    tactus_control_role role;
    uint8_t report_id;
    uint16_t link_collection;
    int32_t logical_min;
    int32_t logical_max;
    int32_t target_min;
    int32_t target_max;
    uint16_t bit_size;
    int has_null;
    int has_last;
    int32_t last_value;
    int group_index;
    char name[64];
} win32_hid_control;

typedef struct win32_button_group {
    uint32_t usage_page;
    uint16_t link_collection;
    uint8_t report_id;
    uint32_t *control_ids;
    size_t control_count;
    size_t control_capacity;
} win32_button_group;

typedef struct win32_hid_device {
    HANDLE raw_handle;
    wchar_t *path;
    PHIDP_PREPARSED_DATA preparsed;
    tactus_device_token *token;
    win32_hid_control *controls;
    size_t control_count;
    size_t control_capacity;
    win32_button_group *groups;
    size_t group_count;
    size_t group_capacity;
    USAGE *usage_scratch;
    size_t usage_capacity;
    tactus_frame_entry *frame_entries;
    size_t frame_count;
    size_t frame_capacity;
    int has_report_ids;
    int seen;
} win32_hid_device;

typedef struct win32_state {
    HWND hwnd;
    HANDLE wake_event;
    HINSTANCE instance;
    ATOM class_atom;
    tactus *core;
    int hid_registered;
    int class_owned;
    tactus_device_token *pointer_token;
    tactus_device_token *keyboard_token;
    uint32_t key_role_ids[256];
    win32_hid_device *hid_devices;
    size_t hid_count;
    size_t hid_capacity;
    BYTE *raw_buffer;
    size_t raw_capacity;
    UINT registered_count;
} win32_state;

typedef struct win32_button_event {
    USHORT mask;
    uint32_t control_id;
    int press;
} win32_button_event;

typedef struct win32_hid_top_level {
    USAGE usage_page;
    USAGE usage;
} win32_hid_top_level;

static const wchar_t win32_class_name[] = L"TactusRawInputWindow";

/* HID top-level collections registered for generic raw input and parsed as
 * canonical HID devices. Standard raw mouse/keyboard (0x01/0x02, 0x01/0x06)
 * are registered separately and mapped through the canonical aggregate
 * pointer/keyboard devices below rather than through the HID parser. */
static const win32_hid_top_level win32_hid_top_levels[] = {
    { WIN32_HID_PAGE_GENERIC, WIN32_GD_JOYSTICK },
    { WIN32_HID_PAGE_GENERIC, WIN32_GD_GAMEPAD },
    { WIN32_HID_PAGE_GENERIC, WIN32_GD_KEYPAD },
    { WIN32_HID_PAGE_GENERIC, WIN32_GD_MULTIAXIS },
    { WIN32_HID_PAGE_GENERIC, WIN32_GD_SYSTEM_CONTROL },
    { WIN32_HID_PAGE_CONSUMER, WIN32_CONSUMER_CONTROL },
    { WIN32_HID_PAGE_DIGITIZER, 0x01u }, /* generic digitizer/tablet */
    { WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_PEN }
};

static const win32_button_event win32_button_events[] = {
    { RI_MOUSE_LEFT_BUTTON_DOWN, WIN32_PTR_BUTTON_LEFT, 1 },
    { RI_MOUSE_LEFT_BUTTON_UP, WIN32_PTR_BUTTON_LEFT, 0 },
    { RI_MOUSE_RIGHT_BUTTON_DOWN, WIN32_PTR_BUTTON_RIGHT, 1 },
    { RI_MOUSE_RIGHT_BUTTON_UP, WIN32_PTR_BUTTON_RIGHT, 0 },
    { RI_MOUSE_MIDDLE_BUTTON_DOWN, WIN32_PTR_BUTTON_MIDDLE, 1 },
    { RI_MOUSE_MIDDLE_BUTTON_UP, WIN32_PTR_BUTTON_MIDDLE, 0 },
    { RI_MOUSE_BUTTON_4_DOWN, WIN32_PTR_BUTTON_BACK, 1 },
    { RI_MOUSE_BUTTON_4_UP, WIN32_PTR_BUTTON_BACK, 0 },
    { RI_MOUSE_BUTTON_5_DOWN, WIN32_PTR_BUTTON_FORWARD, 1 },
    { RI_MOUSE_BUTTON_5_UP, WIN32_PTR_BUTTON_FORWARD, 0 },
};

tactus_control_role tactus_win32_mouse_button_to_role(unsigned flag) {
    switch (flag) {
        case RI_MOUSE_LEFT_BUTTON_DOWN:
        case RI_MOUSE_LEFT_BUTTON_UP:
            return TACTUS_ROLE_POINTER_BUTTON_LEFT;
        case RI_MOUSE_RIGHT_BUTTON_DOWN:
        case RI_MOUSE_RIGHT_BUTTON_UP:
            return TACTUS_ROLE_POINTER_BUTTON_RIGHT;
        case RI_MOUSE_MIDDLE_BUTTON_DOWN:
        case RI_MOUSE_MIDDLE_BUTTON_UP:
            return TACTUS_ROLE_POINTER_BUTTON_MIDDLE;
        case RI_MOUSE_BUTTON_4_DOWN:
        case RI_MOUSE_BUTTON_4_UP:
            return TACTUS_ROLE_POINTER_BUTTON_BACK;
        case RI_MOUSE_BUTTON_5_DOWN:
        case RI_MOUSE_BUTTON_5_UP:
            return TACTUS_ROLE_POINTER_BUTTON_FORWARD;
        default:
            return TACTUS_ROLE_NONE;
    }
}

static tactus_control_role win32_vkey_to_role(unsigned vkey) {
    if (vkey >= 'A' && vkey <= 'Z') {
        return (tactus_control_role)(TACTUS_ROLE_KEY_A + (vkey - 'A'));
    }
    if (vkey >= '0' && vkey <= '9') {
        return (tactus_control_role)(TACTUS_ROLE_KEY_0 + (vkey - '0'));
    }
    if (vkey >= VK_F1 && vkey <= VK_F12) {
        return (tactus_control_role)(TACTUS_ROLE_KEY_F1 + (vkey - VK_F1));
    }

    switch (vkey) {
        case VK_ESCAPE: return TACTUS_ROLE_KEY_ESCAPE;
        case VK_TAB: return TACTUS_ROLE_KEY_TAB;
        case VK_CAPITAL: return TACTUS_ROLE_KEY_CAPS_LOCK;
        case VK_BACK: return TACTUS_ROLE_KEY_BACKSPACE;
        case VK_RETURN: return TACTUS_ROLE_KEY_ENTER;
        case VK_SPACE: return TACTUS_ROLE_KEY_SPACE;

        case VK_LSHIFT: case VK_SHIFT: return TACTUS_ROLE_KEY_LEFT_SHIFT;
        case VK_RSHIFT: return TACTUS_ROLE_KEY_RIGHT_SHIFT;
        case VK_LCONTROL: case VK_CONTROL: return TACTUS_ROLE_KEY_LEFT_CONTROL;
        case VK_RCONTROL: return TACTUS_ROLE_KEY_RIGHT_CONTROL;
        case VK_LMENU: case VK_MENU: return TACTUS_ROLE_KEY_LEFT_ALT;
        case VK_RMENU: return TACTUS_ROLE_KEY_RIGHT_ALT;
        case VK_LWIN: return TACTUS_ROLE_KEY_LEFT_SUPER;
        case VK_RWIN: return TACTUS_ROLE_KEY_RIGHT_SUPER;

        case VK_OEM_MINUS: return TACTUS_ROLE_KEY_MINUS;
        case VK_OEM_PLUS: return TACTUS_ROLE_KEY_EQUAL;
        case VK_OEM_4: return TACTUS_ROLE_KEY_LEFT_BRACKET;
        case VK_OEM_6: return TACTUS_ROLE_KEY_RIGHT_BRACKET;
        case VK_OEM_5: return TACTUS_ROLE_KEY_BACKSLASH;
        case VK_OEM_102: return TACTUS_ROLE_KEY_BACKSLASH;
        case VK_OEM_1: return TACTUS_ROLE_KEY_SEMICOLON;
        case VK_OEM_7: return TACTUS_ROLE_KEY_APOSTROPHE;
        case VK_OEM_3: return TACTUS_ROLE_KEY_GRAVE;
        case VK_OEM_COMMA: return TACTUS_ROLE_KEY_COMMA;
        case VK_OEM_PERIOD: return TACTUS_ROLE_KEY_PERIOD;
        case VK_OEM_2: return TACTUS_ROLE_KEY_SLASH;

        case VK_INSERT: return TACTUS_ROLE_KEY_INSERT;
        case VK_DELETE: return TACTUS_ROLE_KEY_DELETE;
        case VK_HOME: return TACTUS_ROLE_KEY_HOME;
        case VK_END: return TACTUS_ROLE_KEY_END;
        case VK_PRIOR: return TACTUS_ROLE_KEY_PAGE_UP;
        case VK_NEXT: return TACTUS_ROLE_KEY_PAGE_DOWN;
        case VK_UP: return TACTUS_ROLE_KEY_UP;
        case VK_DOWN: return TACTUS_ROLE_KEY_DOWN;
        case VK_LEFT: return TACTUS_ROLE_KEY_LEFT;
        case VK_RIGHT: return TACTUS_ROLE_KEY_RIGHT;

        case VK_NUMPAD0: return TACTUS_ROLE_KEY_KP_0;
        case VK_NUMPAD1: return TACTUS_ROLE_KEY_KP_1;
        case VK_NUMPAD2: return TACTUS_ROLE_KEY_KP_2;
        case VK_NUMPAD3: return TACTUS_ROLE_KEY_KP_3;
        case VK_NUMPAD4: return TACTUS_ROLE_KEY_KP_4;
        case VK_NUMPAD5: return TACTUS_ROLE_KEY_KP_5;
        case VK_NUMPAD6: return TACTUS_ROLE_KEY_KP_6;
        case VK_NUMPAD7: return TACTUS_ROLE_KEY_KP_7;
        case VK_NUMPAD8: return TACTUS_ROLE_KEY_KP_8;
        case VK_NUMPAD9: return TACTUS_ROLE_KEY_KP_9;
        case VK_DECIMAL: return TACTUS_ROLE_KEY_KP_DECIMAL;
        case VK_DIVIDE: return TACTUS_ROLE_KEY_KP_DIVIDE;
        case VK_MULTIPLY: return TACTUS_ROLE_KEY_KP_MULTIPLY;
        case VK_SUBTRACT: return TACTUS_ROLE_KEY_KP_SUBTRACT;
        case VK_ADD: return TACTUS_ROLE_KEY_KP_ADD;
        case VK_NUMLOCK: return TACTUS_ROLE_KEY_NUM_LOCK;

        case VK_SNAPSHOT: return TACTUS_ROLE_KEY_PRINT_SCREEN;
        case VK_SCROLL: return TACTUS_ROLE_KEY_SCROLL_LOCK;
        case VK_PAUSE: return TACTUS_ROLE_KEY_PAUSE;
        case VK_APPS: return TACTUS_ROLE_KEY_MENU;

        case VK_MEDIA_NEXT_TRACK: return TACTUS_ROLE_MEDIA_NEXT;
        case VK_MEDIA_PREV_TRACK: return TACTUS_ROLE_MEDIA_PREVIOUS;
        case VK_MEDIA_STOP: return TACTUS_ROLE_MEDIA_STOP;
        case VK_MEDIA_PLAY_PAUSE: return TACTUS_ROLE_MEDIA_PLAY_PAUSE;
        case VK_VOLUME_MUTE: return TACTUS_ROLE_MEDIA_MUTE;
        case VK_VOLUME_UP: return TACTUS_ROLE_MEDIA_VOLUME_UP;
        case VK_VOLUME_DOWN: return TACTUS_ROLE_MEDIA_VOLUME_DOWN;
        default: return TACTUS_ROLE_NONE;
    }
}

tactus_control_role tactus_win32_raw_key_role(
    unsigned vkey, unsigned make_code, unsigned flags) {
    const int extended = (flags & RI_KEY_E0) != 0;

    /* Numpad Enter is the extended form of VK_RETURN. */
    if (vkey == VK_RETURN) {
        return extended ? TACTUS_ROLE_KEY_KP_ENTER : TACTUS_ROLE_KEY_ENTER;
    }

    /* Numpad keys share scan codes with navigation keys when Num Lock is off;
     * navigation keys carry the E0 prefix and fall through to VKey mapping. */
    if (!extended) {
        switch (make_code) {
            case 0x52: return TACTUS_ROLE_KEY_KP_0;
            case 0x4F: return TACTUS_ROLE_KEY_KP_1;
            case 0x50: return TACTUS_ROLE_KEY_KP_2;
            case 0x51: return TACTUS_ROLE_KEY_KP_3;
            case 0x4B: return TACTUS_ROLE_KEY_KP_4;
            case 0x4C: return TACTUS_ROLE_KEY_KP_5;
            case 0x4D: return TACTUS_ROLE_KEY_KP_6;
            case 0x47: return TACTUS_ROLE_KEY_KP_7;
            case 0x48: return TACTUS_ROLE_KEY_KP_8;
            case 0x49: return TACTUS_ROLE_KEY_KP_9;
            case 0x53: return TACTUS_ROLE_KEY_KP_DECIMAL;
            case 0x37: return TACTUS_ROLE_KEY_KP_MULTIPLY;
            case 0x4A: return TACTUS_ROLE_KEY_KP_SUBTRACT;
            case 0x4E: return TACTUS_ROLE_KEY_KP_ADD;
            default: break;
        }
    } else if (make_code == 0x35) {
        return TACTUS_ROLE_KEY_KP_DIVIDE;
    }

    switch (vkey) {
        case VK_SHIFT:
            return make_code == 0x36
                ? TACTUS_ROLE_KEY_RIGHT_SHIFT
                : TACTUS_ROLE_KEY_LEFT_SHIFT;
        case VK_CONTROL:
            return extended
                ? TACTUS_ROLE_KEY_RIGHT_CONTROL
                : TACTUS_ROLE_KEY_LEFT_CONTROL;
        case VK_MENU:
            return extended
                ? TACTUS_ROLE_KEY_RIGHT_ALT
                : TACTUS_ROLE_KEY_LEFT_ALT;
        default:
            return win32_vkey_to_role(vkey);
    }
}

/* ------------------------------------------------------------------------- */
/* HID usage mapping and device classification.                              */

typedef struct win32_key_usage {
    tactus_control_role role;
    uint32_t usage;
} win32_key_usage;

/* Physical HID keyboard usages (Keyboard/Keypad page 0x07). These identifiers
 * are layout independent; no active-layout text translation is performed. */
static const win32_key_usage win32_key_usages[] = {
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

static tactus_control_role win32_hid_keyboard_usage_to_role(uint32_t usage) {
    if (usage == 0x64u) return TACTUS_ROLE_KEY_BACKSLASH;
    for (size_t i = 0;
         i < sizeof(win32_key_usages) / sizeof(win32_key_usages[0]); ++i) {
        if (win32_key_usages[i].usage == usage) {
            return win32_key_usages[i].role;
        }
    }
    return TACTUS_ROLE_NONE;
}

static uint32_t win32_role_to_hid_keyboard_usage(tactus_control_role role) {
    for (size_t i = 0;
         i < sizeof(win32_key_usages) / sizeof(win32_key_usages[0]); ++i) {
        if (win32_key_usages[i].role == role) {
            return win32_key_usages[i].usage;
        }
    }
    return 0;
}

static tactus_control_role win32_hid_consumer_usage_to_role(uint32_t usage) {
    switch (usage) {
        case WIN32_CONSUMER_PLAY_PAUSE:
            return TACTUS_ROLE_MEDIA_PLAY_PAUSE;
        case WIN32_CONSUMER_STOP: return TACTUS_ROLE_MEDIA_STOP;
        case WIN32_CONSUMER_NEXT: return TACTUS_ROLE_MEDIA_NEXT;
        case WIN32_CONSUMER_PREVIOUS: return TACTUS_ROLE_MEDIA_PREVIOUS;
        case WIN32_CONSUMER_VOLUME_UP: return TACTUS_ROLE_MEDIA_VOLUME_UP;
        case WIN32_CONSUMER_VOLUME_DOWN: return TACTUS_ROLE_MEDIA_VOLUME_DOWN;
        case WIN32_CONSUMER_MUTE: return TACTUS_ROLE_MEDIA_MUTE;
        default: return TACTUS_ROLE_NONE;
    }
}

static tactus_control_role win32_hid_gamepad_button_role(uint32_t usage) {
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

static tactus_control_role win32_hid_button_role(
    uint32_t class_flags, uint32_t usage_page, uint32_t usage) {
    if (usage_page == WIN32_HID_PAGE_BUTTON) {
        if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0) {
            return win32_hid_gamepad_button_role(usage);
        }
        return TACTUS_ROLE_NONE;
    }
    if (usage_page == WIN32_HID_PAGE_CONSUMER) {
        return win32_hid_consumer_usage_to_role(usage);
    }
    if (usage_page == WIN32_HID_PAGE_KEYBOARD) {
        return win32_hid_keyboard_usage_to_role(usage);
    }
    return TACTUS_ROLE_NONE;
}

static uint32_t win32_hid_top_level_class(USAGE page, USAGE usage) {
    if (page == WIN32_HID_PAGE_GENERIC) {
        switch (usage) {
            case WIN32_GD_JOYSTICK: return TACTUS_DEVICE_CLASS_JOYSTICK;
            case WIN32_GD_GAMEPAD: return TACTUS_DEVICE_CLASS_GAMEPAD;
            case WIN32_GD_KEYPAD: return TACTUS_DEVICE_CLASS_KEYBOARD;
            case WIN32_GD_MULTIAXIS: return TACTUS_DEVICE_CLASS_MULTI_AXIS;
            case WIN32_GD_SYSTEM_CONTROL:
                return TACTUS_DEVICE_CLASS_OTHER;
            default: return 0;
        }
    }
    if (page == WIN32_HID_PAGE_CONSUMER && usage == WIN32_CONSUMER_CONTROL) {
        return TACTUS_DEVICE_CLASS_MEDIA;
    }
    if (page == WIN32_HID_PAGE_DIGITIZER &&
        (usage == 0x01u || usage == WIN32_DIGITIZER_PEN)) {
        return TACTUS_DEVICE_CLASS_TABLET;
    }
    return 0;
}

static const char *win32_hid_class_label(uint32_t class_flags) {
    if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0)
        return "Windows HID Gamepad";
    if ((class_flags & TACTUS_DEVICE_CLASS_JOYSTICK) != 0)
        return "Windows HID Joystick";
    if ((class_flags & TACTUS_DEVICE_CLASS_MULTI_AXIS) != 0)
        return "Windows HID Multi-Axis Device";
    if ((class_flags & TACTUS_DEVICE_CLASS_TABLET) != 0)
        return "Windows HID Tablet";
    if ((class_flags & TACTUS_DEVICE_CLASS_MEDIA) != 0)
        return "Windows HID Media Controls";
    if ((class_flags & TACTUS_DEVICE_CLASS_KEYBOARD) != 0)
        return "Windows HID Keypad";
    return "Windows HID Device";
}

static tactus_control_role win32_hid_axis_role(
    uint32_t class_flags, uint32_t usage_page, uint32_t usage) {
    if (usage_page != WIN32_HID_PAGE_GENERIC) return TACTUS_ROLE_NONE;
    if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0) {
        switch (usage) {
            case WIN32_GD_X: return TACTUS_ROLE_GAMEPAD_LEFT_STICK_X;
            case WIN32_GD_Y: return TACTUS_ROLE_GAMEPAD_LEFT_STICK_Y;
            case WIN32_GD_Z: return TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER;
            case WIN32_GD_RX: return TACTUS_ROLE_GAMEPAD_RIGHT_STICK_X;
            case WIN32_GD_RY: return TACTUS_ROLE_GAMEPAD_RIGHT_STICK_Y;
            case WIN32_GD_RZ: return TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER;
            default: return TACTUS_ROLE_NONE;
        }
    }
    if ((class_flags &
         (TACTUS_DEVICE_CLASS_JOYSTICK | TACTUS_DEVICE_CLASS_MULTI_AXIS)) != 0) {
        switch (usage) {
            case WIN32_GD_X: return TACTUS_ROLE_JOYSTICK_X;
            case WIN32_GD_Y: return TACTUS_ROLE_JOYSTICK_Y;
            case WIN32_GD_Z: return TACTUS_ROLE_JOYSTICK_Z;
            case WIN32_GD_RX: return TACTUS_ROLE_JOYSTICK_RX;
            case WIN32_GD_RY: return TACTUS_ROLE_JOYSTICK_RY;
            case WIN32_GD_RZ: return TACTUS_ROLE_JOYSTICK_RZ;
            case WIN32_GD_SLIDER: return TACTUS_ROLE_JOYSTICK_SLIDER;
            case WIN32_GD_DIAL: return TACTUS_ROLE_JOYSTICK_DIAL;
            case WIN32_GD_WHEEL: return TACTUS_ROLE_JOYSTICK_WHEEL;
            default: return TACTUS_ROLE_NONE;
        }
    }
    return TACTUS_ROLE_NONE;
}

static int win32_hid_is_generic_axis(uint32_t usage) {
    return usage >= WIN32_GD_X && usage <= WIN32_GD_WHEEL;
}

static int win32_hid_is_digitizer_axis(uint32_t usage) {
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

static int win32_hid_is_digitizer_button(uint32_t usage) {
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

static int win32_hid_parse_button_caps(
    win32_hid_device *dev, uint32_t class_flags, const HIDP_CAPS *caps) {
    if (caps->NumberInputButtonCaps == 0) return 0;
    if (caps->NumberInputButtonCaps > WIN32_MAX_HID_CAPS) return -1;
    const USHORT cap_count = caps->NumberInputButtonCaps;
    HIDP_BUTTON_CAPS *button_caps =
        (HIDP_BUTTON_CAPS *)calloc(cap_count, sizeof(*button_caps));
    if (!button_caps) return -1;
    USHORT length = cap_count;
    NTSTATUS status =
        HidP_GetButtonCaps(HidP_Input, button_caps, &length, dev->preparsed);
    if (status != HIDP_STATUS_SUCCESS) {
        free(button_caps);
        return -1;
    }
    int result = 0;
    for (USHORT i = 0; i < length && result == 0; ++i) {
        const HIDP_BUTTON_CAPS *cap = &button_caps[i];
        if (cap->ReportID != 0) dev->has_report_ids = 1;
        USAGE first = 0, last = 0;
        if (cap->IsRange) {
            first = cap->Range.UsageMin;
            last = cap->Range.UsageMax;
            if (last < first) continue;
        } else {
            first = cap->NotRange.Usage;
            last = first;
        }
        for (uint32_t usage = first; usage <= last; ++usage) {
            if (usage == 0) {
                continue;
            }
            win32_hid_control control;
            memset(&control, 0, sizeof(control));
            control.kind = TACTUS_CONTROL_KIND_BUTTON;
            control.role = win32_hid_button_role(
                class_flags, cap->UsagePage, usage);
            control.usage_page = cap->UsagePage;
            control.usage = usage;
            control.native_type = WIN32_NATIVE_HID;
            control.native_code =
                ((uint32_t)cap->UsagePage << 16) | (usage & 0xFFFFu);
            control.report_id = cap->ReportID;
            control.link_collection = cap->LinkCollection;
            control.logical_min = 0;
            control.logical_max = 1;
            control.target_min = 0;
            control.target_max = 1;
            control.bit_size = 1;
            control.group_index = -1;

            int duplicate = 0;
            for (size_t j = 0; j < dev->control_count; ++j) {
                const win32_hid_control *existing = &dev->controls[j];
                if (existing->report_id == control.report_id &&
                    existing->link_collection == control.link_collection &&
                    existing->usage_page == control.usage_page &&
                    existing->usage == control.usage) {
                    duplicate = 1;
                    break;
                }
            }
            if (duplicate) {
                continue;
            }
            if (dev->control_count >= WIN32_MAX_HID_CONTROLS) {
                result = -1;
                break;
            }
            int group_index = -1;
            for (size_t g = 0; g < dev->group_count; ++g) {
                if (dev->groups[g].usage_page == cap->UsagePage &&
                    dev->groups[g].link_collection == cap->LinkCollection &&
                    dev->groups[g].report_id == cap->ReportID) {
                    group_index = (int)g;
                    break;
                }
            }
            if (group_index < 0) {
                if (dev->group_count >= WIN32_MAX_HID_GROUPS) {
                    result = -1;
                    break;
                }
                if (dev->group_count == dev->group_capacity) {
                    size_t next = dev->group_capacity
                        ? dev->group_capacity * 2u : 8u;
                    if (next > WIN32_MAX_HID_GROUPS)
                        next = WIN32_MAX_HID_GROUPS;
                    win32_button_group *grown =
                        (win32_button_group *)realloc(
                            dev->groups, next * sizeof(*grown));
                    if (!grown) {
                        result = -1;
                        break;
                    }
                    dev->groups = grown;
                    dev->group_capacity = next;
                }
                group_index = (int)dev->group_count;
                dev->groups[dev->group_count++] = (win32_button_group){
                    .usage_page = cap->UsagePage,
                    .link_collection = cap->LinkCollection,
                    .report_id = cap->ReportID,
                };
            }
            control.group_index = group_index;
            if (dev->control_count == dev->control_capacity) {
                size_t next = dev->control_capacity
                    ? dev->control_capacity * 2u : 16u;
                if (next > WIN32_MAX_HID_CONTROLS) {
                    next = WIN32_MAX_HID_CONTROLS;
                }
                win32_hid_control *grown = (win32_hid_control *)realloc(
                    dev->controls, next * sizeof(*grown));
                if (!grown) {
                    result = -1;
                    break;
                }
                dev->controls = grown;
                dev->control_capacity = next;
            }
            control.id = (uint32_t)dev->control_count + 1u;
            dev->controls[dev->control_count++] = control;
        }
    }
    free(button_caps);
    return result;
}

static int win32_hid_add_value_control(
    win32_hid_device *dev, uint32_t class_flags, const HIDP_VALUE_CAPS *cap,
    uint32_t usage) {
    if (dev->control_count >= WIN32_MAX_HID_CONTROLS) return -1;
    const int64_t lmin64 = (int64_t)cap->LogicalMin;
    const int64_t lmax64 = (int64_t)cap->LogicalMax;
    if (lmax64 <= lmin64 || lmin64 < INT32_MIN || lmax64 > INT32_MAX) return 0;
    const int32_t lmin = (int32_t)lmin64;
    const int32_t lmax = (int32_t)lmax64;

    win32_hid_control control;
    memset(&control, 0, sizeof(control));
    control.usage_page = cap->UsagePage;
    control.usage = usage;
    control.native_type = WIN32_NATIVE_HID;
    control.native_code =
        ((uint32_t)cap->UsagePage << 16) | (usage & 0xFFFFu);
    control.report_id = cap->ReportID;
    control.link_collection = cap->LinkCollection;
    control.logical_min = lmin;
    control.logical_max = lmax;
    control.bit_size = cap->BitSize;
    control.has_null = cap->HasNull ? 1 : 0;
    control.group_index = -1;

    if (cap->UsagePage == WIN32_HID_PAGE_GENERIC &&
        usage == WIN32_GD_HAT_SWITCH) {
        control.kind = TACTUS_CONTROL_KIND_HAT;
        control.target_min = 0;
        control.target_max = 8;
    } else if (cap->UsagePage == WIN32_HID_PAGE_GENERIC &&
               win32_hid_is_generic_axis(usage)) {
        control.kind = cap->IsAbsolute
            ? TACTUS_CONTROL_KIND_ABSOLUTE_AXIS
            : TACTUS_CONTROL_KIND_RELATIVE_AXIS;
        control.role = win32_hid_axis_role(
            class_flags, cap->UsagePage, usage);
        if (cap->IsAbsolute) {
            const int bipolar = lmin < 0 && lmax > 0;
            control.flags =
                bipolar ? (uint32_t)TACTUS_CONTROL_FLAG_BIPOLAR : 0u;
            control.target_min =
                bipolar ? -TACTUS_AXIS_FULL_SCALE : 0;
            control.target_max = TACTUS_AXIS_FULL_SCALE;
        }
    } else if (cap->UsagePage == WIN32_HID_PAGE_DIGITIZER &&
               win32_hid_is_digitizer_axis(usage)) {
        control.kind = cap->IsAbsolute
            ? TACTUS_CONTROL_KIND_ABSOLUTE_AXIS
            : TACTUS_CONTROL_KIND_RELATIVE_AXIS;
        if (cap->IsAbsolute) {
            const int bipolar = lmin < 0 && lmax > 0;
            control.flags =
                bipolar ? (uint32_t)TACTUS_CONTROL_FLAG_BIPOLAR : 0u;
            control.target_min =
                bipolar ? -TACTUS_AXIS_FULL_SCALE : 0;
            control.target_max = TACTUS_AXIS_FULL_SCALE;
        }
    } else if (cap->UsagePage == WIN32_HID_PAGE_DIGITIZER &&
               win32_hid_is_digitizer_button(usage)) {
        control.kind = TACTUS_CONTROL_KIND_BUTTON;
        control.target_min = 0;
        control.target_max = 1;
    } else if (cap->UsagePage == WIN32_HID_PAGE_KEYBOARD ||
               cap->UsagePage == WIN32_HID_PAGE_BUTTON) {
        control.kind = TACTUS_CONTROL_KIND_BUTTON;
        control.role = win32_hid_button_role(
            class_flags, cap->UsagePage, usage);
        control.target_min = 0;
        control.target_max = 1;
    } else if (cap->UsagePage == WIN32_HID_PAGE_CONSUMER) {
        control.role = win32_hid_consumer_usage_to_role(usage);
        if (!cap->IsAbsolute) {
            control.kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS;
        } else if (lmax - lmin == 1 || cap->BitSize <= 1) {
            control.kind = TACTUS_CONTROL_KIND_BUTTON;
            control.target_min = 0;
            control.target_max = 1;
        } else {
            const int bipolar = lmin < 0 && lmax > 0;
            control.kind = TACTUS_CONTROL_KIND_ABSOLUTE_AXIS;
            control.flags =
                bipolar ? (uint32_t)TACTUS_CONTROL_FLAG_BIPOLAR : 0u;
            control.target_min =
                bipolar ? -TACTUS_AXIS_FULL_SCALE : 0;
            control.target_max = TACTUS_AXIS_FULL_SCALE;
        }
    } else if (!cap->IsAbsolute) {
        control.kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS;
    } else if (lmax - lmin == 1 || cap->BitSize <= 1) {
        control.kind = TACTUS_CONTROL_KIND_BUTTON;
        control.target_min = 0;
        control.target_max = 1;
    } else {
        const int bipolar = lmin < 0 && lmax > 0;
        control.kind = TACTUS_CONTROL_KIND_ABSOLUTE_AXIS;
        control.flags =
            bipolar ? (uint32_t)TACTUS_CONTROL_FLAG_BIPOLAR : 0u;
        control.target_min =
            bipolar ? -TACTUS_AXIS_FULL_SCALE : 0;
        control.target_max = TACTUS_AXIS_FULL_SCALE;
    }

    if (control.kind == TACTUS_CONTROL_KIND_RELATIVE_AXIS) {
        control.target_min = 0;
        control.target_max = 0;
    }

    for (size_t j = 0; j < dev->control_count; ++j) {
        const win32_hid_control *existing = &dev->controls[j];
        if (existing->report_id == control.report_id &&
            existing->link_collection == control.link_collection &&
            existing->usage_page == control.usage_page &&
            existing->usage == control.usage) {
            return 0;
        }
    }
    if (dev->control_count == dev->control_capacity) {
        size_t next = dev->control_capacity
            ? dev->control_capacity * 2u : 16u;
        if (next > WIN32_MAX_HID_CONTROLS) next = WIN32_MAX_HID_CONTROLS;
        win32_hid_control *grown = (win32_hid_control *)realloc(
            dev->controls, next * sizeof(*grown));
        if (!grown) return -1;
        dev->controls = grown;
        dev->control_capacity = next;
    }
    control.id = (uint32_t)dev->control_count + 1u;
    dev->controls[dev->control_count++] = control;
    return 1;
}

static int win32_hid_parse_value_caps(
    win32_hid_device *dev, uint32_t class_flags, const HIDP_CAPS *caps) {
    if (caps->NumberInputValueCaps == 0) return 0;
    if (caps->NumberInputValueCaps > WIN32_MAX_HID_CAPS) return -1;
    const USHORT cap_count = caps->NumberInputValueCaps;
    HIDP_VALUE_CAPS *value_caps =
        (HIDP_VALUE_CAPS *)calloc(cap_count, sizeof(*value_caps));
    if (!value_caps) return -1;
    USHORT length = cap_count;
    NTSTATUS status =
        HidP_GetValueCaps(HidP_Input, value_caps, &length, dev->preparsed);
    if (status != HIDP_STATUS_SUCCESS) {
        free(value_caps);
        return -1;
    }
    int result = 0;
    for (USHORT i = 0; i < length && result == 0; ++i) {
        const HIDP_VALUE_CAPS *cap = &value_caps[i];
        if (cap->ReportID != 0) dev->has_report_ids = 1;
        USAGE first = 0, last = 0;
        if (cap->IsRange) {
            first = cap->Range.UsageMin;
            last = cap->Range.UsageMax;
            if (last < first) continue;
        } else {
            first = cap->NotRange.Usage;
            last = first;
        }
        for (uint32_t usage = first; usage <= last; ++usage) {
            if (usage != 0) {
                const int added = win32_hid_add_value_control(
                    dev, class_flags, cap, usage);
                if (added < 0) {
                    result = -1;
                    break;
                }
            }
        }
    }
    free(value_caps);
    return result;
}

/* ------------------------------------------------------------------------- */
/* HID device lifetime and descriptor registration.                          */

static wchar_t *win32_wcsdup(const wchar_t *text) {
    if (!text) return NULL;
    const size_t length = wcslen(text);
    if (length > (SIZE_MAX / sizeof(wchar_t)) - 1u) return NULL;
    wchar_t *copy = (wchar_t *)malloc((length + 1u) * sizeof(wchar_t));
    if (!copy) return NULL;
    memcpy(copy, text, (length + 1u) * sizeof(wchar_t));
    return copy;
}

static int win32_utf16_to_utf8(
    const wchar_t *source, char *destination, size_t destination_capacity) {
    if (!source || !destination || destination_capacity == 0) return 0;
    const int written = WideCharToMultiByte(
        CP_UTF8, 0, source, -1, destination,
        (int)(destination_capacity > INT_MAX ? INT_MAX : destination_capacity),
        NULL, NULL);
    if (written <= 0) {
        destination[0] = '\0';
        return 0;
    }
    destination[destination_capacity - 1u] = '\0';
    return 1;
}

static void win32_hid_free_device(
    tactus *core, win32_hid_device *dev, int unregister_device) {
    if (!dev) return;
    if (unregister_device && dev->token && core) {
        tactus_core_unregister_device(core, dev->token);
    }
    dev->token = NULL;
    free(dev->path);
    if (dev->preparsed) HidD_FreePreparsedData(dev->preparsed);
    free(dev->controls);
    free(dev->groups);
    free(dev->usage_scratch);
    free(dev->frame_entries);
    memset(dev, 0, sizeof(*dev));
}

static const char *win32_hid_kind_name(tactus_control_kind kind) {
    switch (kind) {
        case TACTUS_CONTROL_KIND_BUTTON: return "HID Button";
        case TACTUS_CONTROL_KIND_SWITCH: return "HID Switch";
        case TACTUS_CONTROL_KIND_HAT: return "HID Hat";
        case TACTUS_CONTROL_KIND_RELATIVE_AXIS: return "HID Relative Axis";
        case TACTUS_CONTROL_KIND_ABSOLUTE_AXIS: return "HID Absolute Axis";
        default: return "HID Control";
    }
}

static int win32_hid_register(
    tactus *core, win32_hid_device *dev, uint32_t class_flags,
    uint32_t vendor_id, uint32_t product_id, const char *name) {
    if (dev->control_count == 0) return -1;
    tactus_control_desc *descs = (tactus_control_desc *)calloc(
        dev->control_count, sizeof(*descs));
    if (!descs) return -1;
    for (size_t i = 0; i < dev->control_count; ++i) {
        win32_hid_control *control = &dev->controls[i];
        snprintf(control->name, sizeof(control->name),
                 "%s 0x%04X:%04X", win32_hid_kind_name(control->kind),
                 (unsigned)control->usage_page, (unsigned)control->usage);
        int32_t min_value = 0;
        int32_t max_value = 0;
        const char *unit = NULL;
        switch (control->kind) {
            case TACTUS_CONTROL_KIND_BUTTON:
            case TACTUS_CONTROL_KIND_SWITCH:
                min_value = 0;
                max_value = 1;
                break;
            case TACTUS_CONTROL_KIND_HAT:
                min_value = 0;
                max_value = 8;
                break;
            case TACTUS_CONTROL_KIND_RELATIVE_AXIS:
                min_value = INT32_MIN;
                max_value = INT32_MAX;
                unit = "count";
                break;
            case TACTUS_CONTROL_KIND_ABSOLUTE_AXIS:
                min_value = control->target_min;
                max_value = control->target_max;
                unit = "normalized";
                break;
            default:
                break;
        }
        descs[i] = (tactus_control_desc){
            .kind = control->kind,
            .flags = control->flags,
            .role = control->role,
            .usage_page = control->usage_page,
            .usage = control->usage,
            .native_type = control->native_type,
            .native_code = control->native_code,
            .min_value = min_value,
            .max_value = max_value,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = control->name,
            .unit = unit,
        };
    }
    const tactus_device_desc device = {
        .class_flags = class_flags,
        .vendor_id = vendor_id,
        .product_id = product_id,
        .bus = 0,
        .name = name,
        .controls = descs,
        .control_count = (uint32_t)dev->control_count,
    };
    dev->token = tactus_core_register_device(core, &device);
    free(descs);
    return dev->token ? 0 : -1;
}

static int win32_hid_open(
    tactus *core, HANDLE raw_handle, const wchar_t *path,
    win32_hid_device *dev) {
    memset(dev, 0, sizeof(*dev));
    dev->raw_handle = raw_handle;
    dev->path = win32_wcsdup(path);
    if (!dev->path) return -1;

    HANDLE file = CreateFileW(
        path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        win32_hid_free_device(core, dev, 0);
        return -1;
    }

    PHIDP_PREPARSED_DATA preparsed = NULL;
    if (!HidD_GetPreparsedData(file, &preparsed) || !preparsed) {
        CloseHandle(file);
        win32_hid_free_device(core, dev, 0);
        return -1;
    }
    dev->preparsed = preparsed;

    HIDP_CAPS caps;
    memset(&caps, 0, sizeof(caps));
    if (HidP_GetCaps(preparsed, &caps) != HIDP_STATUS_SUCCESS) {
        CloseHandle(file);
        win32_hid_free_device(core, dev, 0);
        return -1;
    }
    const uint32_t class_flags =
        win32_hid_top_level_class(caps.UsagePage, caps.Usage);
    if (class_flags == 0) {
        CloseHandle(file);
        win32_hid_free_device(core, dev, 0);
        return -1;
    }

    uint32_t vendor_id = 0;
    uint32_t product_id = 0;
    HIDD_ATTRIBUTES attributes;
    memset(&attributes, 0, sizeof(attributes));
    attributes.Size = sizeof(attributes);
    if (HidD_GetAttributes(file, &attributes)) {
        vendor_id = attributes.VendorID;
        product_id = attributes.ProductID;
    }

    char name[160];
    name[0] = '\0';
    wchar_t product[128];
    memset(product, 0, sizeof(product));
    if (HidD_GetProductString(file, product, sizeof(product)) &&
        product[0] != L'\0') {
        (void)win32_utf16_to_utf8(product, name, sizeof(name));
    }
    if (name[0] == '\0') {
        snprintf(name, sizeof(name), "%s",
                 win32_hid_class_label(class_flags));
    }

    int parsed = win32_hid_parse_button_caps(dev, class_flags, &caps);
    if (parsed == 0) {
        parsed = win32_hid_parse_value_caps(dev, class_flags, &caps);
    }
    if (parsed != 0 || dev->control_count == 0) {
        CloseHandle(file);
        win32_hid_free_device(core, dev, 0);
        return -1;
    }
    if (dev->group_count > 0) {
        dev->usage_capacity = WIN32_MAX_USAGES;
        dev->usage_scratch =
            (USAGE *)calloc(dev->usage_capacity, sizeof(*dev->usage_scratch));
        if (!dev->usage_scratch) {
            CloseHandle(file);
            win32_hid_free_device(core, dev, 0);
            return -1;
        }
    }

    const int registered = win32_hid_register(
        core, dev, class_flags, vendor_id, product_id, name);
    CloseHandle(file);
    if (registered != 0) {
        win32_hid_free_device(core, dev, 0);
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* HID report decoding. Raw Input cannot query state, so values are decoded  */
/* from every report and only changes are emitted for stateful controls.      */

static int win32_hid_control_value(
    const win32_hid_control *control, ULONG raw, int32_t *out) {
    if (!control) return 0;
    return tactus_hid_decode_value(
        control->kind, control->logical_min, control->logical_max,
        control->target_min, control->target_max, control->bit_size,
        (uint32_t)raw, out);
}

static int win32_hid_frame_add(
    win32_hid_device *dev, uint32_t control_id, int32_t value) {
    if (dev->frame_count == dev->frame_capacity) {
        const size_t next = dev->frame_capacity
            ? dev->frame_capacity * 2u : 16u;
        tactus_frame_entry *grown = (tactus_frame_entry *)realloc(
            dev->frame_entries, next * sizeof(*grown));
        if (!grown) return 0;
        dev->frame_entries = grown;
        dev->frame_capacity = next;
    }
    dev->frame_entries[dev->frame_count++] = (tactus_frame_entry){
        .control_id = control_id,
        .value = value,
        .flags = 0,
    };
    return 1;
}

static void win32_hid_record_stateful(
    win32_hid_device *dev, win32_hid_control *control, int32_t value) {
    /* win32_flush clears has_last. Suppress neutral absent controls on the
     * first report after a flush instead of emitting a zero event for every
     * button/axis that was not present in that report. Non-neutral values are
     * still emitted immediately, and later changes to zero remain visible. */
    if (!control->has_last && value == 0) {
        control->has_last = 1;
        control->last_value = 0;
        return;
    }
    if (control->has_last && control->last_value == value) return;
    if (!win32_hid_frame_add(dev, control->id, value)) return;
    control->has_last = 1;
    control->last_value = value;
}

static void win32_hid_process_report(
    tactus *core, win32_state *st, win32_hid_device *dev,
    const BYTE *report_data, UINT report_size, uint64_t timestamp) {
    (void)st;
    if (!core || !dev || !dev->preparsed || !dev->token || !report_data ||
        report_size == 0) {
        return;
    }
    uint8_t report_id = 0;
    if (dev->has_report_ids) {
        report_id = report_data[0];
    }
    dev->frame_count = 0;

    /* Button arrays: one HidP_GetUsages call per (page, link, report ID). */
    for (size_t g = 0; g < dev->group_count; ++g) {
        const win32_button_group *group = &dev->groups[g];
        if (group->report_id != report_id) continue;
        if (!dev->usage_scratch || dev->usage_capacity == 0) continue;
        ULONG usage_length = (ULONG)dev->usage_capacity;
        const NTSTATUS status = HidP_GetUsages(
            HidP_Input, group->usage_page, group->link_collection,
            dev->usage_scratch, &usage_length, dev->preparsed,
            (PCHAR)report_data, (ULONG)report_size);
        if (status != HIDP_STATUS_SUCCESS) continue;
        for (size_t i = 0; i < dev->control_count; ++i) {
            win32_hid_control *control = &dev->controls[i];
            if (control->kind != TACTUS_CONTROL_KIND_BUTTON ||
                control->group_index != (int)g) {
                continue;
            }
            int present = 0;
            for (ULONG u = 0; u < usage_length; ++u) {
                if ((uint32_t)dev->usage_scratch[u] == control->usage) {
                    present = 1;
                    break;
                }
            }
            win32_hid_record_stateful(dev, control, present ? 1 : 0);
        }
    }

    /* Value controls (axes, hats, binary value caps, consumer controls). */
    for (size_t i = 0; i < dev->control_count; ++i) {
        win32_hid_control *control = &dev->controls[i];
        if (control->kind == TACTUS_CONTROL_KIND_BUTTON &&
            control->group_index >= 0) {
            continue;
        }
        if (control->report_id != report_id) continue;
        ULONG raw = 0;
        const NTSTATUS status = HidP_GetUsageValue(
            HidP_Input, control->usage_page, control->link_collection,
            control->usage, &raw, dev->preparsed, (PCHAR)report_data,
            (ULONG)report_size);
        if (status == HIDP_STATUS_NULL) {
            if (control->kind == TACTUS_CONTROL_KIND_RELATIVE_AXIS) continue;
            win32_hid_record_stateful(dev, control, 0);
            continue;
        }
        if (status != HIDP_STATUS_SUCCESS) continue;
        int32_t value = 0;
        if (!win32_hid_control_value(control, raw, &value)) continue;
        if (control->kind == TACTUS_CONTROL_KIND_RELATIVE_AXIS) {
            if (value != 0) {
                (void)win32_hid_frame_add(dev, control->id, value);
            }
        } else {
            win32_hid_record_stateful(dev, control, value);
        }
    }

    if (dev->frame_count == 0) return;
    (void)tactus_core_submit_frame(
        core, dev->token, timestamp, 0, dev->frame_entries,
        dev->frame_count);
    dev->frame_count = 0;
}

static void win32_hid_handle_raw(
    tactus *core, win32_state *st, win32_hid_device *dev,
    const RAWHID *hid) {
    if (!dev || !hid || hid->dwSizeHid == 0 || hid->dwCount == 0) return;
    uint64_t timestamp = tactus_now_ns();
    for (DWORD i = 0; i < hid->dwCount; ++i) {
        const BYTE *report_data = hid->bRawData +
            (size_t)i * (size_t)hid->dwSizeHid;
        win32_hid_process_report(
            core, st, dev, report_data, (UINT)hid->dwSizeHid, timestamp);
        timestamp = tactus_now_ns();
    }
}

/* ------------------------------------------------------------------------- */
/* HID enumeration and hotplug reconciliation.                               */

static int win32_hid_reserve(win32_state *st, size_t needed) {
    if (needed <= st->hid_capacity) return 0;
    size_t next = st->hid_capacity ? st->hid_capacity * 2u : 8u;
    while (next < needed) {
        if (next > SIZE_MAX / 2u) return -1;
        next *= 2u;
    }
    if (next > SIZE_MAX / sizeof(win32_hid_device)) return -1;
    win32_hid_device *grown = (win32_hid_device *)realloc(
        st->hid_devices, next * sizeof(*grown));
    if (!grown) return -1;
    st->hid_devices = grown;
    st->hid_capacity = next;
    return 0;
}

static wchar_t *win32_raw_device_path(HANDLE handle) {
    UINT length = 0;
    const UINT first = GetRawInputDeviceInfoW(
        handle, RIDI_DEVICENAME, NULL, &length);
    if (first == (UINT)-1 || length == 0) return NULL;
    if ((size_t)length >= SIZE_MAX / sizeof(wchar_t)) return NULL;
    wchar_t *path =
        (wchar_t *)calloc((size_t)length + 1u, sizeof(wchar_t));
    if (!path) return NULL;
    UINT capacity = length;
    const UINT got = GetRawInputDeviceInfoW(
        handle, RIDI_DEVICENAME, path, &capacity);
    if (got == (UINT)-1 || path[0] == L'\0') {
        free(path);
        return NULL;
    }
    path[length] = L'\0';
    return path;
}

static win32_hid_device *win32_find_hid_by_handle(
    win32_state *st, HANDLE raw_handle) {
    if (!st || !raw_handle) return NULL;
    for (size_t i = 0; i < st->hid_count; ++i) {
        if (st->hid_devices[i].raw_handle == raw_handle) {
            return &st->hid_devices[i];
        }
    }
    /* Handles may be reissued after a device change; reconcile by path. */
    wchar_t *path = win32_raw_device_path(raw_handle);
    if (!path) return NULL;
    win32_hid_device *found = NULL;
    for (size_t i = 0; i < st->hid_count; ++i) {
        if (st->hid_devices[i].path &&
            wcscmp(st->hid_devices[i].path, path) == 0) {
            st->hid_devices[i].raw_handle = raw_handle;
            found = &st->hid_devices[i];
            break;
        }
    }
    free(path);
    return found;
}

static void win32_hid_rescan(tactus *core, win32_state *st) {
    if (!core || !st) return;
    UINT count = 0;
    const UINT queried = GetRawInputDeviceList(
        NULL, &count, (UINT)sizeof(RAWINPUTDEVICELIST));
    if (queried == (UINT)-1 || count == 0) {
        if (count == 0) {
            for (size_t i = 0; i < st->hid_count; ++i) {
                win32_hid_free_device(core, &st->hid_devices[i], 1);
            }
            st->hid_count = 0;
        }
        return;
    }
    if ((size_t)count > SIZE_MAX / sizeof(RAWINPUTDEVICELIST)) return;
    RAWINPUTDEVICELIST *list = (RAWINPUTDEVICELIST *)calloc(
        count, sizeof(*list));
    if (!list) return;
    UINT got = count;
    if (GetRawInputDeviceList(list, &got, (UINT)sizeof(*list)) == (UINT)-1) {
        free(list);
        return;
    }
    for (size_t i = 0; i < st->hid_count; ++i) {
        st->hid_devices[i].seen = 0;
    }

    for (UINT i = 0; i < got; ++i) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        wchar_t *path = win32_raw_device_path(list[i].hDevice);
        if (!path) continue;
        win32_hid_device *existing = NULL;
        for (size_t j = 0; j < st->hid_count; ++j) {
            if (st->hid_devices[j].path &&
                wcscmp(st->hid_devices[j].path, path) == 0) {
                existing = &st->hid_devices[j];
                break;
            }
        }
        if (existing) {
            existing->seen = 1;
            existing->raw_handle = list[i].hDevice;
            free(path);
            continue;
        }
        if (win32_hid_reserve(st, st->hid_count + 1u) != 0) {
            free(path);
            continue;
        }
        win32_hid_device candidate;
        if (win32_hid_open(
                core, list[i].hDevice, path, &candidate) == 0) {
            candidate.seen = 1;
            st->hid_devices[st->hid_count++] = candidate;
        }
        free(path);
    }
    free(list);

    size_t kept = 0;
    for (size_t i = 0; i < st->hid_count; ++i) {
        win32_hid_device *device = &st->hid_devices[i];
        if (!device->seen) {
            win32_hid_free_device(core, device, 1);
            continue;
        }
        if (kept != i) st->hid_devices[kept] = *device;
        ++kept;
    }
    st->hid_count = kept;
}

/* ------------------------------------------------------------------------- */
/* Canonical raw mouse and keyboard aggregates.                              */

static int win32_register_standard_devices(
    tactus *core, win32_state *st) {
    static const struct {
        uint32_t id;
        uint32_t role;
        uint32_t usage;
        const char *name;
        const char *unit;
    } pointer_specs[9] = {
        { WIN32_PTR_X, TACTUS_ROLE_POINTER_X, WIN32_GD_X,
          "Pointer X", "count" },
        { WIN32_PTR_Y, TACTUS_ROLE_POINTER_Y, WIN32_GD_Y,
          "Pointer Y", "count" },
        { WIN32_PTR_WHEEL_X, TACTUS_ROLE_WHEEL_X, 0,
          "Horizontal Wheel", "120 per detent" },
        { WIN32_PTR_WHEEL_Y, TACTUS_ROLE_WHEEL_Y, WIN32_GD_WHEEL,
          "Wheel Y", "120 per detent" },
        { WIN32_PTR_BUTTON_LEFT, TACTUS_ROLE_POINTER_BUTTON_LEFT, 1,
          "Left Button", NULL },
        { WIN32_PTR_BUTTON_RIGHT, TACTUS_ROLE_POINTER_BUTTON_RIGHT, 2,
          "Right Button", NULL },
        { WIN32_PTR_BUTTON_MIDDLE, TACTUS_ROLE_POINTER_BUTTON_MIDDLE, 3,
          "Middle Button", NULL },
        { WIN32_PTR_BUTTON_BACK, TACTUS_ROLE_POINTER_BUTTON_BACK, 4,
          "Back Button", NULL },
        { WIN32_PTR_BUTTON_FORWARD, TACTUS_ROLE_POINTER_BUTTON_FORWARD, 5,
          "Forward Button", NULL },
    };
    tactus_control_desc pointer_controls[9];
    memset(pointer_controls, 0, sizeof(pointer_controls));
    for (size_t i = 0; i < 9; ++i) {
        const int is_button = i >= 4;
        pointer_controls[i] = (tactus_control_desc){
            .kind = is_button
                ? TACTUS_CONTROL_KIND_BUTTON
                : TACTUS_CONTROL_KIND_RELATIVE_AXIS,
            .flags = 0,
            .role = (tactus_control_role)pointer_specs[i].role,
            .usage_page = is_button ? WIN32_HID_PAGE_BUTTON : 0x01u,
            .usage = pointer_specs[i].usage,
            .native_type = WIN32_NATIVE_MOUSE,
            .native_code = pointer_specs[i].id,
            .min_value = is_button ? 0 : INT32_MIN,
            .max_value = is_button ? 1 : INT32_MAX,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = pointer_specs[i].name,
            .unit = pointer_specs[i].unit,
        };
    }
    const tactus_device_desc pointer_device = {
        .class_flags = TACTUS_DEVICE_CLASS_POINTER,
        .vendor_id = 0,
        .product_id = 0,
        .bus = 0,
        .name = "Windows Raw Mouse",
        .controls = pointer_controls,
        .control_count = 9,
    };
    st->pointer_token = tactus_core_register_device(core, &pointer_device);
    if (!st->pointer_token) return -1;

    enum {
        KEY_ROLE_COUNT =
            (int)TACTUS_ROLE_KEY_MENU - (int)TACTUS_ROLE_KEY_A + 1
    };
    tactus_control_desc key_controls[KEY_ROLE_COUNT];
    char key_names[KEY_ROLE_COUNT][32];
    memset(key_controls, 0, sizeof(key_controls));
    memset(key_names, 0, sizeof(key_names));
    uint32_t key_count = 0;
    for (uint32_t offset = 0; offset < (uint32_t)KEY_ROLE_COUNT; ++offset) {
        const tactus_control_role role =
            (tactus_control_role)((int)TACTUS_ROLE_KEY_A + (int)offset);
        const uint32_t usage = win32_role_to_hid_keyboard_usage(role);
        if (usage == 0) continue;
        const uint32_t id = key_count + 1u;
        snprintf(key_names[key_count], sizeof(key_names[key_count]),
                 "Keyboard Usage 0x%02X", (unsigned)usage);
        key_controls[key_count] = (tactus_control_desc){
            .kind = TACTUS_CONTROL_KIND_BUTTON,
            .flags = 0,
            .role = role,
            .usage_page = WIN32_HID_PAGE_KEYBOARD,
            .usage = usage,
            .native_type = WIN32_NATIVE_KEYBOARD,
            .native_code = usage,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = key_names[key_count],
            .unit = NULL,
        };
        if ((uint32_t)role < 256u) {
            st->key_role_ids[(uint32_t)role] = id;
        }
        ++key_count;
    }
    const tactus_device_desc keyboard_device = {
        .class_flags = TACTUS_DEVICE_CLASS_KEYBOARD,
        .vendor_id = 0,
        .product_id = 0,
        .bus = 0,
        .name = "Windows Raw Keyboard",
        .controls = key_controls,
        .control_count = key_count,
    };
    st->keyboard_token = tactus_core_register_device(core, &keyboard_device);
    if (!st->keyboard_token) {
        tactus_core_unregister_device(core, st->pointer_token);
        st->pointer_token = NULL;
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Raw input handling and Win32 event loop.                                  */

static void win32_handle_mouse(
    tactus *core, win32_state *st, const RAWMOUSE *mouse) {
    if (!st->pointer_token || !mouse) return;
    tactus_frame_entry entries[16];
    size_t count = 0;
    const uint64_t timestamp = tactus_now_ns();

    if ((mouse->usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
        const int32_t dx = (int32_t)mouse->lLastX;
        const int32_t dy = (int32_t)mouse->lLastY;
        if (dx != 0) {
            entries[count++] = (tactus_frame_entry){
                .control_id = WIN32_PTR_X, .value = dx, .flags = 0 };
        }
        if (dy != 0) {
            entries[count++] = (tactus_frame_entry){
                .control_id = WIN32_PTR_Y, .value = dy, .flags = 0 };
        }
    }
    if ((mouse->usButtonFlags & RI_MOUSE_WHEEL) != 0) {
        const int32_t delta = (int32_t)(int16_t)mouse->usButtonData;
        if (delta != 0) {
            entries[count++] = (tactus_frame_entry){
                .control_id = WIN32_PTR_WHEEL_Y,
                .value = delta,
                .flags = 0,
            };
        }
    }
    if ((mouse->usButtonFlags & RI_MOUSE_HWHEEL) != 0) {
        const int32_t delta = (int32_t)(int16_t)mouse->usButtonData;
        if (delta != 0) {
            entries[count++] = (tactus_frame_entry){
                .control_id = WIN32_PTR_WHEEL_X,
                .value = delta,
                .flags = 0,
            };
        }
    }
    for (size_t i = 0;
         i < sizeof(win32_button_events) / sizeof(win32_button_events[0]);
         ++i) {
        const win32_button_event *be = &win32_button_events[i];
        if ((mouse->usButtonFlags & be->mask) != 0) {
            entries[count++] = (tactus_frame_entry){
                .control_id = be->control_id,
                .value = be->press,
                .flags = 0,
            };
        }
    }
    if (count == 0) return;
    (void)tactus_core_submit_frame(
        core, st->pointer_token, timestamp, 0, entries, count);
}

static void win32_handle_keyboard(
    tactus *core, win32_state *st, const RAWKEYBOARD *keyboard) {
    if (!st->keyboard_token || !keyboard) return;
    if (keyboard->VKey == 0 || keyboard->VKey == 0xFF) return;
    const tactus_control_role role = tactus_win32_raw_key_role(
        (unsigned)keyboard->VKey, (unsigned)keyboard->MakeCode,
        (unsigned)keyboard->Flags);
    if (role == TACTUS_ROLE_NONE || (uint32_t)role >= 256u) return;
    const uint32_t control_id = st->key_role_ids[(uint32_t)role];
    if (control_id == 0) return;
    const int press = (keyboard->Flags & RI_KEY_BREAK) == 0 ? 1 : 0;
    const tactus_frame_entry entry = {
        .control_id = control_id,
        .value = press,
        .flags = 0,
    };
    (void)tactus_core_submit_frame(
        core, st->keyboard_token, tactus_now_ns(), 0, &entry, 1);
}

static const RAWINPUT *win32_read_raw_input(
    win32_state *st, HRAWINPUT raw_handle) {
    UINT size = 0;
    const UINT queried = GetRawInputData(
        raw_handle, RID_INPUT, NULL, &size, (UINT)sizeof(RAWINPUTHEADER));
    if (queried == (UINT)-1 || size < sizeof(RAWINPUTHEADER)) return NULL;
    if ((size_t)size > st->raw_capacity) {
        BYTE *grown = (BYTE *)realloc(st->raw_buffer, size);
        if (!grown) return NULL;
        st->raw_buffer = grown;
        st->raw_capacity = size;
    }
    UINT copied = size;
    const UINT got = GetRawInputData(
        raw_handle, RID_INPUT, st->raw_buffer, &copied,
        (UINT)sizeof(RAWINPUTHEADER));
    if (got == (UINT)-1 || got < sizeof(RAWINPUTHEADER)) return NULL;
    return (const RAWINPUT *)st->raw_buffer;
}

static void win32_handle_raw_input(
    tactus *core, win32_state *st, HRAWINPUT raw_handle) {
    const RAWINPUT *raw = win32_read_raw_input(st, raw_handle);
    if (!raw) return;
    if (raw->header.dwType == RIM_TYPEMOUSE) {
        win32_handle_mouse(core, st, &raw->data.mouse);
    } else if (raw->header.dwType == RIM_TYPEKEYBOARD) {
        win32_handle_keyboard(core, st, &raw->data.keyboard);
    } else if (raw->header.dwType == RIM_TYPEHID) {
        win32_hid_device *device =
            win32_find_hid_by_handle(st, raw->header.hDevice);
        if (!device) {
            win32_hid_rescan(core, st);
            device = win32_find_hid_by_handle(st, raw->header.hDevice);
        }
        if (device) {
            win32_hid_handle_raw(core, st, device, &raw->data.hid);
        }
    }
}

static LRESULT CALLBACK win32_window_proc(
    HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    win32_state *st =
        (win32_state *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)lp;
        st = create ? (win32_state *)create->lpCreateParams : NULL;
        if (!st) return FALSE;
        st->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        return TRUE;
    }
    if (msg == WM_INPUT) {
        if (st && st->core) {
            win32_handle_raw_input(st->core, st, (HRAWINPUT)lp);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (msg == WM_INPUT_DEVICE_CHANGE) {
        (void)wp;
        (void)lp;
        if (st && st->core) {
            win32_hid_rescan(st->core, st);
        }
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (st) st->hwnd = NULL;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int win32_register_raw(win32_state *st) {
    RAWINPUTDEVICE base[2];
    memset(base, 0, sizeof(base));
    base[0] = (RAWINPUTDEVICE){
        .usUsagePage = WIN32_HID_PAGE_GENERIC,
        .usUsage = WIN32_GD_POINTER,
        .dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY,
        .hwndTarget = st->hwnd,
    };
    base[1] = (RAWINPUTDEVICE){
        .usUsagePage = WIN32_HID_PAGE_GENERIC,
        .usUsage = WIN32_GD_KEYBOARD,
        .dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY,
        .hwndTarget = st->hwnd,
    };
    if (!RegisterRawInputDevices(base, 2, sizeof(base[0]))) return -1;
    st->registered_count = 2;
    for (size_t i = 0;
         i < sizeof(win32_hid_top_levels) /
                 sizeof(win32_hid_top_levels[0]);
         ++i) {
        RAWINPUTDEVICE device = {
            .usUsagePage = win32_hid_top_levels[i].usage_page,
            .usUsage = win32_hid_top_levels[i].usage,
            .dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY,
            .hwndTarget = st->hwnd,
        };
        if (RegisterRawInputDevices(&device, 1, sizeof(device))) {
            st->hid_registered = 1;
            ++st->registered_count;
        }
    }
    return 0;
}

static void win32_unregister_raw(win32_state *st) {
    if (!st || st->registered_count == 0) return;
    RAWINPUTDEVICE base[2];
    memset(base, 0, sizeof(base));
    base[0] = (RAWINPUTDEVICE){
        .usUsagePage = WIN32_HID_PAGE_GENERIC,
        .usUsage = WIN32_GD_POINTER,
        .dwFlags = RIDEV_REMOVE,
        .hwndTarget = NULL,
    };
    base[1] = (RAWINPUTDEVICE){
        .usUsagePage = WIN32_HID_PAGE_GENERIC,
        .usUsage = WIN32_GD_KEYBOARD,
        .dwFlags = RIDEV_REMOVE,
        .hwndTarget = NULL,
    };
    (void)RegisterRawInputDevices(base, 2, sizeof(base[0]));
    for (size_t i = 0;
         i < sizeof(win32_hid_top_levels) /
                 sizeof(win32_hid_top_levels[0]);
         ++i) {
        RAWINPUTDEVICE device = {
            .usUsagePage = win32_hid_top_levels[i].usage_page,
            .usUsage = win32_hid_top_levels[i].usage,
            .dwFlags = RIDEV_REMOVE,
            .hwndTarget = NULL,
        };
        (void)RegisterRawInputDevices(&device, 1, sizeof(device));
    }
    st->registered_count = 0;
    st->hid_registered = 0;
}

static void win32_stop(tactus *core) {
    if (!core) return;
    win32_state *st = (win32_state *)core->backend;
    if (!st) return;
    for (size_t i = 0; i < st->hid_count; ++i) {
        win32_hid_free_device(core, &st->hid_devices[i], 1);
    }
    free(st->hid_devices);
    st->hid_devices = NULL;
    st->hid_count = 0;
    st->hid_capacity = 0;
    if (st->keyboard_token) {
        tactus_core_unregister_device(core, st->keyboard_token);
        st->keyboard_token = NULL;
    }
    if (st->pointer_token) {
        tactus_core_unregister_device(core, st->pointer_token);
        st->pointer_token = NULL;
    }
    win32_unregister_raw(st);
    if (st->hwnd) {
        DestroyWindow(st->hwnd);
        st->hwnd = NULL;
    }
    if (st->class_owned && st->instance) {
        UnregisterClassW(win32_class_name, st->instance);
    }
    if (st->wake_event) CloseHandle(st->wake_event);
    free(st->raw_buffer);
    free(st);
    core->backend = NULL;
}

static void win32_wake(tactus *core) {
    if (!core) return;
    win32_state *st = (win32_state *)core->backend;
    if (st && st->wake_event) SetEvent(st->wake_event);
}

static void win32_flush(tactus *core) {
    if (!core) return;
    win32_state *st = (win32_state *)core->backend;
    if (!st) return;
    MSG message;
    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            PostQuitMessage((int)message.wParam);
            break;
        }
        if (message.message == WM_INPUT) {
            (void)win32_read_raw_input(st, (HRAWINPUT)message.lParam);
            if (st->hwnd) {
                (void)DefWindowProcW(
                    st->hwnd, message.message, message.wParam, message.lParam);
            }
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    for (size_t i = 0; i < st->hid_count; ++i) {
        win32_hid_device *device = &st->hid_devices[i];
        device->frame_count = 0;
        for (size_t j = 0; j < device->control_count; ++j) {
            device->controls[j].has_last = 0;
            device->controls[j].last_value = 0;
        }
    }
}

static void win32_wait(tactus *core) {
    if (!core) return;
    win32_state *st = (win32_state *)core->backend;
    if (!st || !st->wake_event) return;
    for (;;) {
        if (tactus_internal_stopping(core)) return;
        const HANDLE handles[1] = { st->wake_event };
        const DWORD wait = MsgWaitForMultipleObjectsEx(
            1, handles, INFINITE, QS_ALLINPUT,
            MWMO_INPUTAVAILABLE);
        if (tactus_internal_stopping(core)) return;
        if (wait == WAIT_OBJECT_0) return;
        if (wait == WAIT_OBJECT_0 + 1) {
            MSG message;
            while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) return;
                TranslateMessage(&message);
                DispatchMessageW(&message);
                if (tactus_internal_stopping(core)) return;
            }
            return;
        }
        if (wait == WAIT_FAILED || wait == WAIT_TIMEOUT) return;
        if (wait < WAIT_OBJECT_0 || wait >= WAIT_OBJECT_0 + 1) {
            return;
        }
    }
}

static int win32_start(tactus *core, char *err, size_t err_cap) {
    win32_state *st = (win32_state *)calloc(1, sizeof(*st));
    if (!st) {
        if (err && err_cap) snprintf(err, err_cap, "Win32: out of memory");
        return -1;
    }
    st->core = core;
    core->backend = st;
    unsigned long error = 0;

    st->wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!st->wake_event) {
        error = (unsigned long)GetLastError();
        goto fail;
    }
    st->instance = GetModuleHandleW(NULL);
    WNDCLASSEXW window_class;
    memset(&window_class, 0, sizeof(window_class));
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = win32_window_proc;
    window_class.hInstance = st->instance;
    window_class.lpszClassName = win32_class_name;
    st->class_atom = RegisterClassExW(&window_class);
    if (st->class_atom) {
        st->class_owned = 1;
    } else if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        error = (unsigned long)GetLastError();
        goto fail;
    }
    st->hwnd = CreateWindowExW(
        0, win32_class_name, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
        st->instance, st);
    if (!st->hwnd) {
        error = (unsigned long)GetLastError();
        goto fail;
    }
    if (win32_register_raw(st) != 0) {
        error = (unsigned long)GetLastError();
        goto fail;
    }
    if (win32_register_standard_devices(core, st) != 0) {
        error = (unsigned long)GetLastError();
        if (error == 0) error = ERROR_NOT_ENOUGH_MEMORY;
        goto fail;
    }
    win32_hid_rescan(core, st);
    return 0;

fail:
    if (err && err_cap) {
        snprintf(err, err_cap, "Win32 Raw Input start failed (%lu)", error);
    }
    win32_stop(core);
    return -1;
}

const tactus_backend_ops tactus_win32_ops = {
    .name = "win32-raw-input",
    .flags = TACTUS_CAP_HOTPLUG,
    .start = win32_start,
    .stop = win32_stop,
    .wake = win32_wake,
    .flush = win32_flush,
    .wait = win32_wait,
};
