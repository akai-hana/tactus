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
 * Raw HID digitizer/touch-pad collections map finger/pen contact lifecycles to
 * contact events, kept writable HID handles provide LED/report outputs, and
 * standard raw keyboard presses are translated through the active Windows
 * keyboard layout with dead-key composition into text events. Optional
 * dynamically loaded adapters expose XInput (xinput1_4/1_3/9_1_0) and WinRT
 * Windows.Gaming.Input Gamepad controllers as ordinary gamepad devices with
 * rumble. Windows raw input has no native gesture recognition protocol, so
 * TACTUS_CAP_GESTURES is not advertised.
 *
 * Coverage limits are documented here rather than claimed at runtime:
 *   - Raw Input HID covers HID-exposed controls, not arbitrary vendor
 *     protocols; XInput and WinRT Gaming Input gamepads are covered by the
 *     optional adapters when the corresponding system components exist.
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
#define WIN32_DIGITIZER_TOUCH_SCREEN 0x04u
#define WIN32_DIGITIZER_TOUCH_PAD 0x05u
#define WIN32_DIGITIZER_PRESSURE 0x30u
#define WIN32_DIGITIZER_IN_RANGE 0x32u
#define WIN32_DIGITIZER_TILT_X 0x3Du
#define WIN32_DIGITIZER_TILT_Y 0x3Eu
#define WIN32_DIGITIZER_TIP_SWITCH 0x42u
#define WIN32_DIGITIZER_BARREL_SWITCH 0x44u
#define WIN32_DIGITIZER_CONTACT_ID 0x51u

#define WIN32_MAX_CONTACTS 32u

#define WIN32_NATIVE_HID_OUTPUT_LED 4u
#define WIN32_NATIVE_HID_FEATURE_LED 5u
#define WIN32_NATIVE_HID_OUTPUT_REPORT 6u
#define WIN32_NATIVE_HID_FEATURE_REPORT 7u
#define WIN32_NATIVE_XINPUT 8u
#define WIN32_NATIVE_WINRT 9u
#define WIN32_MAX_WINRT_DEVICES 8u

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

typedef struct win32_output_map {
    uint32_t id;
    tactus_output_kind kind;
    uint32_t native_type;
    uint32_t native_code;
    uint8_t report_id;
    uint16_t link_collection;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t report_size;
    int32_t min_value;
    int32_t max_value;
    char name[64];
} win32_output_map;

typedef struct win32_contact_slot {
    uint16_t link_collection;
    uint8_t report_id;
    uint8_t active;
    uint32_t contact_id;
    int32_t x;
    int32_t y;
    int32_t pressure;
    int32_t tilt_x;
    int32_t tilt_y;
} win32_contact_slot;

typedef struct win32_hid_device {
    HANDLE raw_handle;
    HANDLE file;
    int file_writable;
    wchar_t *path;
    PHIDP_PREPARSED_DATA preparsed;
    tactus_device_token *token;
    win32_hid_control *controls;
    size_t control_count;
    size_t control_capacity;
    win32_button_group *groups;
    size_t group_count;
    size_t group_capacity;
    win32_output_map *outputs;
    size_t output_count;
    size_t output_capacity;
    win32_contact_slot *contacts;
    size_t contact_count;
    size_t contact_capacity;
    USAGE *usage_scratch;
    size_t usage_capacity;
    tactus_frame_entry *frame_entries;
    size_t frame_count;
    size_t frame_capacity;
    int has_report_ids;
    uint32_t digitizer_usage;
    int seen;
} win32_hid_device;

/* Dynamically loaded XInput adapter types (avoids linking xinput at build). */
typedef struct win32_xinput_gamepad {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
} win32_xinput_gamepad;

typedef struct win32_xinput_state {
    DWORD dwPacketNumber;
    win32_xinput_gamepad Gamepad;
} win32_xinput_state;

typedef struct win32_xinput_vibration {
    WORD wLeftMotorSpeed;
    WORD wRightMotorSpeed;
} win32_xinput_vibration;

#define WIN32_XINPUT_WINAPI __stdcall

typedef DWORD (WIN32_XINPUT_WINAPI *win32_xinput_get_state_fn)(
    DWORD index, win32_xinput_state *state);
typedef DWORD (WIN32_XINPUT_WINAPI *win32_xinput_set_state_fn)(
    DWORD index, const win32_xinput_vibration *vibration);

typedef struct win32_xinput_device {
    DWORD index;
    tactus_device_token *token;
    uint32_t button_ids[14];
    uint16_t last_buttons;
    uint32_t axis_ids[6];
    int32_t last_axes[6];
    int has_state;
    uint64_t rumble_deadline_ms;
} win32_xinput_device;

/* Dynamically loaded WinRT Windows.Gaming.Input adapter types. */
typedef struct win32_winrt_reading {
    UINT64 timestamp;
    INT32 buttons;
    double left_trigger;
    double right_trigger;
    double left_thumb_x;
    double left_thumb_y;
    double right_thumb_x;
    double right_thumb_y;
} win32_winrt_reading;

typedef struct win32_winrt_vibration {
    double left_motor;
    double right_motor;
    double left_trigger;
    double right_trigger;
} win32_winrt_vibration;

_Static_assert(sizeof(win32_winrt_reading) == 64,
               "WinRT GamepadReading ABI size");
_Static_assert(sizeof(win32_winrt_vibration) == 32,
               "WinRT GamepadVibration ABI size");

typedef HRESULT (WINAPI *win32_winrt_create_string_fn)(
    LPCWSTR source, UINT32 length, void **out);
typedef HRESULT (WINAPI *win32_winrt_delete_string_fn)(void *string);
typedef HRESULT (WINAPI *win32_winrt_initialize_fn)(int init_type);
typedef void (WINAPI *win32_winrt_uninitialize_fn)(void);
typedef HRESULT (WINAPI *win32_winrt_get_activation_factory_fn)(
    void *class_id, const GUID *iid, void **factory);

typedef struct win32_winrt_inspectable_vtbl {
    HRESULT (WINAPI *QueryInterface)(void *self, const GUID *iid, void **out);
    ULONG (WINAPI *AddRef)(void *self);
    ULONG (WINAPI *Release)(void *self);
    HRESULT (WINAPI *GetIids)(void *self, ULONG *count, GUID **iids);
    HRESULT (WINAPI *GetRuntimeClassName)(void *self, void **name);
    HRESULT (WINAPI *GetTrustLevel)(void *self, int *level);
} win32_winrt_inspectable_vtbl;

typedef struct win32_winrt_gamepad_statics_vtbl {
    HRESULT (WINAPI *QueryInterface)(void *self, const GUID *iid, void **out);
    ULONG (WINAPI *AddRef)(void *self);
    ULONG (WINAPI *Release)(void *self);
    HRESULT (WINAPI *GetIids)(void *self, ULONG *count, GUID **iids);
    HRESULT (WINAPI *GetRuntimeClassName)(void *self, void **name);
    HRESULT (WINAPI *GetTrustLevel)(void *self, int *level);
    HRESULT (WINAPI *add_GamepadAdded)(void *self, void *handler);
    HRESULT (WINAPI *remove_GamepadAdded)(void *self, void *token);
    HRESULT (WINAPI *add_GamepadRemoved)(void *self, void *handler);
    HRESULT (WINAPI *remove_GamepadRemoved)(void *self, void *token);
    HRESULT (WINAPI *get_Gamepads)(void *self, void **view);
} win32_winrt_gamepad_statics_vtbl;

typedef struct win32_winrt_gamepad_view_vtbl {
    HRESULT (WINAPI *QueryInterface)(void *self, const GUID *iid, void **out);
    ULONG (WINAPI *AddRef)(void *self);
    ULONG (WINAPI *Release)(void *self);
    HRESULT (WINAPI *GetIids)(void *self, ULONG *count, GUID **iids);
    HRESULT (WINAPI *GetRuntimeClassName)(void *self, void **name);
    HRESULT (WINAPI *GetTrustLevel)(void *self, int *level);
    HRESULT (WINAPI *GetAt)(void *self, UINT32 index, void **item);
    HRESULT (WINAPI *get_Size)(void *self, UINT32 *size);
} win32_winrt_gamepad_view_vtbl;

typedef struct win32_winrt_gamepad_vtbl {
    HRESULT (WINAPI *QueryInterface)(void *self, const GUID *iid, void **out);
    ULONG (WINAPI *AddRef)(void *self);
    ULONG (WINAPI *Release)(void *self);
    HRESULT (WINAPI *GetIids)(void *self, ULONG *count, GUID **iids);
    HRESULT (WINAPI *GetRuntimeClassName)(void *self, void **name);
    HRESULT (WINAPI *GetTrustLevel)(void *self, int *level);
    HRESULT (WINAPI *get_Vibration)(
        void *self, win32_winrt_vibration *out);
    HRESULT (WINAPI *put_Vibration)(
        void *self, win32_winrt_vibration vibration);
    HRESULT (WINAPI *GetCurrentReading)(
        void *self, win32_winrt_reading *out);
} win32_winrt_gamepad_vtbl;

typedef struct win32_winrt_device {
    void *gamepad;
    tactus_device_token *token;
    uint32_t button_ids[18];
    uint32_t last_buttons;
    uint32_t axis_ids[6];
    int32_t last_axes[6];
    int has_state;
    uint64_t rumble_deadline_ms;
} win32_winrt_device;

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
    BYTE key_state[256];
    uint32_t pending_high_surrogate;
    win32_hid_device *hid_devices;
    size_t hid_count;
    size_t hid_capacity;
    HMODULE xinput_dll;
    win32_xinput_get_state_fn xinput_get_state;
    win32_xinput_set_state_fn xinput_set_state;
    win32_xinput_device xinput_devices[4];
    HMODULE winrt_dll;
    win32_winrt_create_string_fn winrt_create_string;
    win32_winrt_delete_string_fn winrt_delete_string;
    win32_winrt_initialize_fn winrt_initialize;
    win32_winrt_uninitialize_fn winrt_uninitialize;
    win32_winrt_get_activation_factory_fn winrt_get_factory;
    int winrt_initialized;
    void *winrt_factory;
    win32_winrt_device winrt_devices[WIN32_MAX_WINRT_DEVICES];
    size_t winrt_device_count;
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
    { WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_PEN },
    { WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_TOUCH_SCREEN },
    { WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_TOUCH_PAD }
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
        (usage == 0x01u || usage == WIN32_DIGITIZER_PEN ||
         usage == WIN32_DIGITIZER_TOUCH_SCREEN ||
         usage == WIN32_DIGITIZER_TOUCH_PAD)) {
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

static void win32_hid_note_contact_cap(
    win32_hid_device *dev, uint32_t class_flags,
    uint32_t usage_page, uint32_t usage,
    uint16_t link_collection, uint8_t report_id) {
    if ((class_flags & TACTUS_DEVICE_CLASS_TABLET) == 0) return;
    if (usage_page != WIN32_HID_PAGE_DIGITIZER) return;
    if (usage != WIN32_DIGITIZER_TIP_SWITCH &&
        usage != WIN32_DIGITIZER_IN_RANGE &&
        usage != WIN32_DIGITIZER_CONTACT_ID) {
        return;
    }
    for (size_t i = 0; i < dev->contact_count; ++i) {
        if (dev->contacts[i].link_collection == link_collection &&
            dev->contacts[i].report_id == report_id) {
            return;
        }
    }
    if (dev->contact_count >= WIN32_MAX_CONTACTS) return;
    if (dev->contact_count == dev->contact_capacity) {
        size_t next = dev->contact_capacity
            ? dev->contact_capacity * 2u : 4u;
        if (next > WIN32_MAX_CONTACTS) next = WIN32_MAX_CONTACTS;
        win32_contact_slot *grown = (win32_contact_slot *)realloc(
            dev->contacts, next * sizeof(*grown));
        if (!grown) return;
        dev->contacts = grown;
        dev->contact_capacity = next;
    }
    win32_contact_slot *slot = &dev->contacts[dev->contact_count++];
    memset(slot, 0, sizeof(*slot));
    slot->link_collection = link_collection;
    slot->report_id = report_id;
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
            win32_hid_note_contact_cap(
                dev, class_flags, cap->UsagePage, usage,
                cap->LinkCollection, cap->ReportID);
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
                win32_hid_note_contact_cap(
                    dev, class_flags, cap->UsagePage, usage,
                    cap->LinkCollection, cap->ReportID);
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

static int win32_hid_add_output(
    win32_hid_device *dev, tactus_output_kind kind,
    uint32_t native_type, uint8_t report_id, uint16_t link_collection,
    uint32_t usage_page, uint32_t usage, uint32_t report_size,
    int32_t min_value, int32_t max_value, const char *name) {
    for (size_t i = 0; i < dev->output_count; ++i) {
        const win32_output_map *existing = &dev->outputs[i];
        if (existing->native_type == native_type &&
            existing->report_id == report_id &&
            existing->link_collection == link_collection &&
            existing->usage_page == usage_page &&
            existing->usage == usage) {
            return 0;
        }
    }
    if (dev->output_count >= 256u) return -1;
    if (dev->output_count == dev->output_capacity) {
        size_t next = dev->output_capacity ? dev->output_capacity * 2u : 8u;
        if (next > 256u) next = 256u;
        win32_output_map *grown = (win32_output_map *)realloc(
            dev->outputs, next * sizeof(*grown));
        if (!grown) return -1;
        dev->outputs = grown;
        dev->output_capacity = next;
    }
    win32_output_map *output = &dev->outputs[dev->output_count];
    memset(output, 0, sizeof(*output));
    output->id = (uint32_t)dev->output_count + 1u;
    output->kind = kind;
    output->native_type = native_type;
    output->native_code = (usage_page << 16) | (usage & 0xFFFFu);
    output->report_id = report_id;
    output->link_collection = link_collection;
    output->usage_page = usage_page;
    output->usage = usage;
    output->report_size = report_size;
    output->min_value = min_value;
    output->max_value = max_value;
    snprintf(output->name, sizeof(output->name), "%s", name);
    dev->output_count++;
    return 0;
}

static int win32_hid_parse_led_caps(
    win32_hid_device *dev, HIDP_REPORT_TYPE report_type,
    uint32_t native_type, uint16_t cap_count, uint32_t report_size) {
    if (cap_count == 0) return 0;
    if (cap_count > WIN32_MAX_HID_CAPS) return -1;
    HIDP_VALUE_CAPS *value_caps =
        (HIDP_VALUE_CAPS *)calloc(cap_count, sizeof(*value_caps));
    if (!value_caps) return -1;
    USHORT length = cap_count;
    const NTSTATUS status = HidP_GetValueCaps(
        report_type, value_caps, &length, dev->preparsed);
    if (status != HIDP_STATUS_SUCCESS) {
        free(value_caps);
        return -1;
    }
    int result = 0;
    for (USHORT i = 0; i < length && result == 0; ++i) {
        const HIDP_VALUE_CAPS *cap = &value_caps[i];
        if (cap->UsagePage != 0x08u) continue; /* LED page */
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
            if (usage == 0) continue;
            char name[64];
            snprintf(name, sizeof(name), "HID LED 0x%02X",
                     (unsigned)usage);
            result = win32_hid_add_output(
                dev, TACTUS_OUTPUT_KIND_LED, native_type,
                cap->ReportID, cap->LinkCollection,
                cap->UsagePage, usage, report_size, 0, 1, name);
            if (result != 0) break;
        }
    }
    free(value_caps);
    return result;
}

static int win32_hid_parse_output_caps(
    win32_hid_device *dev, const HIDP_CAPS *caps) {
    int result = win32_hid_parse_led_caps(
        dev, HidP_Output, WIN32_NATIVE_HID_OUTPUT_LED,
        caps->NumberOutputValueCaps, caps->OutputReportByteLength);
    if (result != 0) return -1;
    result = win32_hid_parse_led_caps(
        dev, HidP_Feature, WIN32_NATIVE_HID_FEATURE_LED,
        caps->NumberFeatureValueCaps, caps->FeatureReportByteLength);
    if (result != 0) return -1;
    if (caps->OutputReportByteLength > 0) {
        result = win32_hid_add_output(
            dev, TACTUS_OUTPUT_KIND_OUTPUT_REPORT,
            WIN32_NATIVE_HID_OUTPUT_REPORT, 0, 0, 0, 0,
            caps->OutputReportByteLength, 0, 0, "HID Output Report");
        if (result != 0) return -1;
    }
    if (caps->FeatureReportByteLength > 0) {
        result = win32_hid_add_output(
            dev, TACTUS_OUTPUT_KIND_FEATURE_REPORT,
            WIN32_NATIVE_HID_FEATURE_REPORT, 0, 0, 0, 0,
            caps->FeatureReportByteLength, 0, 0, "HID Feature Report");
        if (result != 0) return -1;
    }
    return 0;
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
    if (dev->file && dev->file != INVALID_HANDLE_VALUE) CloseHandle(dev->file);
    if (dev->raw_handle) dev->raw_handle = NULL;
    free(dev->path);
    if (dev->preparsed) HidD_FreePreparsedData(dev->preparsed);
    free(dev->controls);
    free(dev->groups);
    free(dev->outputs);
    free(dev->contacts);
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
    tactus_output_desc *out_descs = NULL;
    if (dev->output_count > 0) {
        out_descs = (tactus_output_desc *)calloc(
            dev->output_count, sizeof(*out_descs));
        if (!out_descs) {
            free(descs);
            return -1;
        }
        for (size_t i = 0; i < dev->output_count; ++i) {
            const win32_output_map *output = &dev->outputs[i];
            out_descs[i] = (tactus_output_desc){
                .kind = output->kind,
                .flags = 0,
                .usage_page = output->usage_page,
                .usage = output->usage,
                .native_type = output->native_type,
                .native_code = output->native_code,
                .min_value = output->min_value,
                .max_value = output->max_value,
                .report_size = output->report_size,
                .name = output->name,
            };
        }
    }
    uint32_t max_contacts = 0;
    if ((class_flags & TACTUS_DEVICE_CLASS_TABLET) != 0 &&
        dev->contact_count > 0) {
        max_contacts = (uint32_t)dev->contact_count;
        if (max_contacts > 64u) max_contacts = 64u;
    }
    const tactus_device_desc device = {
        .class_flags = class_flags,
        .vendor_id = vendor_id,
        .product_id = product_id,
        .bus = 0,
        .name = name,
        .controls = descs,
        .control_count = (uint32_t)dev->control_count,
        .max_contacts = max_contacts,
        .outputs = out_descs,
        .output_count = (uint32_t)dev->output_count,
    };
    dev->token = tactus_core_register_device(core, &device);
    free(descs);
    free(out_descs);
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
        path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_EXISTING, 0, NULL);
    int file_writable = 1;
    if (file == INVALID_HANDLE_VALUE) {
        file_writable = 0;
        file = CreateFileW(
            path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
            OPEN_EXISTING, 0, NULL);
    }
    if (file == INVALID_HANDLE_VALUE) {
        win32_hid_free_device(core, dev, 0);
        return -1;
    }
    dev->file_writable = file_writable;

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
        win32_hid_free_device(core, dev, 0);
        return -1;
    }
    if (caps.UsagePage == WIN32_HID_PAGE_DIGITIZER) {
        dev->digitizer_usage = caps.Usage;
    }
    if (dev->file_writable &&
        win32_hid_parse_output_caps(dev, &caps) != 0) {
        dev->output_count = 0;
    }
    if (dev->group_count > 0) {
        dev->usage_capacity = WIN32_MAX_USAGES;
        dev->usage_scratch =
            (USAGE *)calloc(dev->usage_capacity, sizeof(*dev->usage_scratch));
        if (!dev->usage_scratch) {
            win32_hid_free_device(core, dev, 0);
            return -1;
        }
    }
    dev->file = file;

    const int registered = win32_hid_register(
        core, dev, class_flags, vendor_id, product_id, name);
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

static int win32_hid_query_usage_raw(
    win32_hid_device *dev, uint32_t page, uint32_t usage,
    uint16_t link_collection, int report_id,
    const BYTE *report_data, UINT report_size, ULONG *out_raw) {
    const win32_hid_control *control = NULL;
    for (size_t i = 0; i < dev->control_count; ++i) {
        const win32_hid_control *candidate = &dev->controls[i];
        if ((int)candidate->report_id == report_id &&
            candidate->link_collection == link_collection &&
            candidate->usage_page == page &&
            candidate->usage == usage) {
            control = candidate;
            break;
        }
    }
    if (!control) return 0;
    ULONG raw = 0;
    const NTSTATUS status = HidP_GetUsageValue(
        HidP_Input, page, link_collection, usage, &raw,
        dev->preparsed, (PCHAR)report_data, (ULONG)report_size);
    if (status == HIDP_STATUS_NULL) return 0;
    if (status != HIDP_STATUS_SUCCESS) return 0;
    if (out_raw) *out_raw = raw;
    return 1;
}

static int win32_hid_query_contact_value(
    win32_hid_device *dev, uint32_t page, uint32_t usage,
    uint16_t link_collection, int report_id,
    const BYTE *report_data, UINT report_size, int32_t *out_value) {
    const win32_hid_control *control = NULL;
    ULONG raw = 0;
    for (size_t i = 0; i < dev->control_count; ++i) {
        const win32_hid_control *candidate = &dev->controls[i];
        if ((int)candidate->report_id == report_id &&
            candidate->link_collection == link_collection &&
            candidate->usage_page == page &&
            candidate->usage == usage) {
            control = candidate;
            break;
        }
    }
    if (!control) return 0;
    const NTSTATUS status = HidP_GetUsageValue(
        HidP_Input, page, link_collection, usage, &raw,
        dev->preparsed, (PCHAR)report_data, (ULONG)report_size);
    if (status == HIDP_STATUS_NULL) return 0;
    if (status != HIDP_STATUS_SUCCESS) return 0;
    int32_t value = 0;
    if (!win32_hid_control_value(control, raw, &value)) return 0;
    if (out_value) *out_value = value;
    return 1;
}

static int win32_hid_query_contact_flag(
    win32_hid_device *dev, uint32_t usage, uint16_t link_collection,
    int report_id, const BYTE *report_data, UINT report_size, int *out_present) {
    *out_present = 0;
    USAGE usages[8];
    ULONG usage_length = 8;
    NTSTATUS status = HidP_GetUsages(
        HidP_Input, WIN32_HID_PAGE_DIGITIZER, link_collection,
        usages, &usage_length, dev->preparsed,
        (PCHAR)report_data, (ULONG)report_size);
    if (status == HIDP_STATUS_SUCCESS) {
        for (ULONG i = 0; i < usage_length; ++i) {
            if ((uint32_t)usages[i] == usage) {
                *out_present = 1;
                return 1;
            }
        }
        return 1;
    }
    int32_t value = 0;
    if (win32_hid_query_contact_value(
            dev, WIN32_HID_PAGE_DIGITIZER, usage, link_collection,
            report_id, report_data, report_size, &value)) {
        *out_present = value != 0;
        return 1;
    }
    return 0;
}

static void win32_hid_submit_contact(
    tactus *core, win32_hid_device *dev, uint64_t timestamp,
    uint32_t contact_id, tactus_contact_phase phase,
    tactus_contact_tool tool, int32_t x, int32_t y,
    int32_t pressure, int32_t tilt_x, int32_t tilt_y) {
    const tactus_contact_event contact = {
        .contact_id = contact_id,
        .phase = phase,
        .tool = tool,
        .x = x,
        .y = y,
        .pressure = pressure,
        .tilt_x = tilt_x,
        .tilt_y = tilt_y,
    };
    (void)tactus_core_submit_contact(
        core, dev->token, timestamp, 0, &contact);
}

static void win32_hid_process_contacts(
    tactus *core, win32_hid_device *dev, uint8_t report_id,
    const BYTE *report_data, UINT report_size, uint64_t timestamp) {
    if (dev->contact_count == 0) return;
    const tactus_contact_tool tool =
        dev->digitizer_usage == WIN32_DIGITIZER_PEN
            ? TACTUS_CONTACT_TOOL_PEN : TACTUS_CONTACT_TOOL_FINGER;
    for (size_t i = 0; i < dev->contact_count; ++i) {
        win32_contact_slot *slot = &dev->contacts[i];
        if (slot->report_id != report_id) continue;
        int tip = 0;
        int in_range = 0;
        const int have_tip = win32_hid_query_contact_flag(
            dev, WIN32_DIGITIZER_TIP_SWITCH, slot->link_collection,
            report_id, report_data, report_size, &tip);
        (void)win32_hid_query_contact_flag(
            dev, WIN32_DIGITIZER_IN_RANGE, slot->link_collection,
            report_id, report_data, report_size, &in_range);
        if (!have_tip) {
            /* Some collections only expose In Range; treat it as contact
             * presence when Tip Switch is absent. */
            tip = in_range;
        }
        int32_t x = slot->x, y = slot->y;
        int32_t pressure = slot->pressure;
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_GENERIC, WIN32_GD_X,
                slot->link_collection, report_id, report_data,
                report_size, &x)) {
            slot->x = x;
        } else {
            x = slot->x;
        }
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_GENERIC, WIN32_GD_Y,
                slot->link_collection, report_id, report_data,
                report_size, &y)) {
            slot->y = y;
        } else {
            y = slot->y;
        }
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_PRESSURE,
                slot->link_collection, report_id, report_data,
                report_size, &pressure)) {
            slot->pressure = pressure;
        } else {
            pressure = slot->pressure;
        }
        int32_t tilt = 0;
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_TILT_X,
                slot->link_collection, report_id, report_data,
                report_size, &tilt)) {
            const win32_hid_control *control = NULL;
            for (size_t c = 0; c < dev->control_count; ++c) {
                if (dev->controls[c].report_id == report_id &&
                    dev->controls[c].link_collection == slot->link_collection &&
                    dev->controls[c].usage_page == WIN32_HID_PAGE_DIGITIZER &&
                    dev->controls[c].usage == WIN32_DIGITIZER_TILT_X) {
                    control = &dev->controls[c];
                    break;
                }
            }
            if (control && control->logical_min >= 0 && control->target_min >= 0) {
                tilt = tilt * 2 - TACTUS_AXIS_FULL_SCALE;
            }
            slot->tilt_x = tilt;
        }
        tilt = 0;
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_TILT_Y,
                slot->link_collection, report_id, report_data,
                report_size, &tilt)) {
            const win32_hid_control *control = NULL;
            for (size_t c = 0; c < dev->control_count; ++c) {
                if (dev->controls[c].report_id == report_id &&
                    dev->controls[c].link_collection == slot->link_collection &&
                    dev->controls[c].usage_page == WIN32_HID_PAGE_DIGITIZER &&
                    dev->controls[c].usage == WIN32_DIGITIZER_TILT_Y) {
                    control = &dev->controls[c];
                    break;
                }
            }
            if (control && control->logical_min >= 0 && control->target_min >= 0) {
                tilt = tilt * 2 - TACTUS_AXIS_FULL_SCALE;
            }
            slot->tilt_y = tilt;
        }
        int have_id = 0;
        uint32_t native_id = 0;
        ULONG raw_id = 0;
        if (win32_hid_query_usage_raw(
                dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_CONTACT_ID,
                slot->link_collection, report_id, report_data,
                report_size, &raw_id)) {
            have_id = 1;
            native_id = (uint32_t)raw_id;
        } else {
            int32_t decoded_id = 0;
            if (win32_hid_query_contact_value(
                    dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_CONTACT_ID,
                    slot->link_collection, report_id, report_data,
                    report_size, &decoded_id)) {
                have_id = 1;
                native_id = (uint32_t)decoded_id;
            }
        }
        const uint32_t next_id = have_id ? native_id + 1u
                                         : (uint32_t)(i + 1u);
        if (slot->active && next_id != slot->contact_id) {
            win32_hid_submit_contact(
                core, dev, timestamp, slot->contact_id,
                TACTUS_CONTACT_PHASE_CANCEL, tool,
                slot->x, slot->y, slot->pressure,
                slot->tilt_x, slot->tilt_y);
            slot->active = 0;
        }
        if (!slot->active) slot->contact_id = next_id;
        if (tip) {
            if (!slot->active) {
                slot->active = 1;
                win32_hid_submit_contact(
                    core, dev, timestamp, slot->contact_id,
                    TACTUS_CONTACT_PHASE_BEGIN, tool, x, y,
                    pressure, slot->tilt_x, slot->tilt_y);
            } else {
                win32_hid_submit_contact(
                    core, dev, timestamp, slot->contact_id,
                    TACTUS_CONTACT_PHASE_UPDATE, tool, x, y,
                    pressure, slot->tilt_x, slot->tilt_y);
            }
        } else if (slot->active) {
            slot->active = 0;
            win32_hid_submit_contact(
                core, dev, timestamp, slot->contact_id,
                TACTUS_CONTACT_PHASE_END, tool, slot->x, slot->y,
                slot->pressure, slot->tilt_x, slot->tilt_y);
        }
    }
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

    win32_hid_process_contacts(
        core, dev, report_id, report_data, report_size, timestamp);
    if (dev->frame_count > 0) {
        (void)tactus_core_submit_frame(
            core, dev->token, timestamp, 0, dev->frame_entries,
            dev->frame_count);
        dev->frame_count = 0;
    }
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

static void win32_submit_text_scalar(
    tactus *core, win32_state *st, WCHAR unit, uint64_t timestamp) {
    if (!core || !st->keyboard_token) return;
    const uint32_t value = (uint32_t)unit;
    if (value >= 0xD800u && value <= 0xDBFFu) {
        st->pending_high_surrogate = value;
        return;
    }
    uint32_t codepoint = value;
    if (value >= 0xDC00u && value <= 0xDFFFu) {
        if (st->pending_high_surrogate != 0) {
            codepoint = 0x10000u +
                ((st->pending_high_surrogate - 0xD800u) << 10) +
                (value - 0xDC00u);
            st->pending_high_surrogate = 0;
        } else {
            return;
        }
    } else if (st->pending_high_surrogate != 0) {
        st->pending_high_surrogate = 0;
    }
    (void)tactus_core_submit_text(
        core, st->keyboard_token, timestamp, 0, codepoint);
}

static void win32_update_key_state(
    win32_state *st, const RAWKEYBOARD *keyboard, int down) {
    BYTE *state = st->key_state;
    const int extended = (keyboard->Flags & RI_KEY_E0) != 0;
    const int down_bit = down ? 0x80 : 0;
    switch (keyboard->VKey) {
        case VK_SHIFT: {
            const UINT scan = MapVirtualKeyW(VK_SHIFT, MAPVK_VK_TO_VSC);
            const int right = keyboard->MakeCode == 0x36u ||
                (keyboard->MakeCode == 0 && scan == 0x36u);
            state[VK_SHIFT] = (BYTE)(down ? 0x80 : 0);
            if (right) state[VK_RSHIFT] = (BYTE)down_bit;
            else state[VK_LSHIFT] = (BYTE)down_bit;
            break;
        }
        case VK_CONTROL:
            state[VK_CONTROL] = (BYTE)down_bit;
            if (extended) state[VK_RCONTROL] = (BYTE)down_bit;
            else state[VK_LCONTROL] = (BYTE)down_bit;
            break;
        case VK_MENU:
            state[VK_MENU] = (BYTE)down_bit;
            if (extended) state[VK_RMENU] = (BYTE)down_bit;
            else state[VK_LMENU] = (BYTE)down_bit;
            break;
        case VK_LSHIFT: state[VK_SHIFT] = state[VK_LSHIFT] = (BYTE)down_bit; break;
        case VK_RSHIFT: state[VK_SHIFT] = state[VK_RSHIFT] = (BYTE)down_bit; break;
        case VK_LCONTROL: state[VK_CONTROL] = state[VK_LCONTROL] = (BYTE)down_bit; break;
        case VK_RCONTROL: state[VK_CONTROL] = state[VK_RCONTROL] = (BYTE)down_bit; break;
        case VK_LMENU: state[VK_MENU] = state[VK_LMENU] = (BYTE)down_bit; break;
        case VK_RMENU: state[VK_MENU] = state[VK_RMENU] = (BYTE)down_bit; break;
        case VK_CAPITAL:
            if (down) state[VK_CAPITAL] ^= 0x01;
            break;
        case VK_NUMLOCK:
            if (down) state[VK_NUMLOCK] ^= 0x01;
            break;
        case VK_SCROLL:
            if (down) state[VK_SCROLL] ^= 0x01;
            break;
        default:
            if (keyboard->VKey < 256u) {
                state[keyboard->VKey] = (BYTE)down_bit;
            }
            break;
    }
}

static void win32_handle_keyboard(
    tactus *core, win32_state *st, const RAWKEYBOARD *keyboard) {
    if (!st->keyboard_token || !keyboard) return;
    if (keyboard->VKey == 0 || keyboard->VKey == 0xFF) return;
    const uint64_t timestamp = tactus_now_ns();
    const int press = (keyboard->Flags & RI_KEY_BREAK) == 0;
    const tactus_control_role role = tactus_win32_raw_key_role(
        (unsigned)keyboard->VKey, (unsigned)keyboard->MakeCode,
        (unsigned)keyboard->Flags);
    win32_update_key_state(st, keyboard, press ? 1 : 0);
    if (press) {
        WCHAR buffer[4];
        memset(buffer, 0, sizeof(buffer));
        HKL layout = GetKeyboardLayout(0);
        const UINT scan = keyboard->MakeCode ? keyboard->MakeCode :
            MapVirtualKeyW(keyboard->VKey, MAPVK_VK_TO_VSC);
        const int translated = ToUnicodeEx(
            keyboard->VKey, scan, (const BYTE *)st->key_state,
            buffer, (int)(sizeof(buffer) / sizeof(buffer[0])), 0, layout);
        if (translated > 0) {
            const int count = translated < 4 ? translated : 4;
            for (int i = 0; i < count; ++i) {
                if (buffer[i] == 0) continue;
                win32_submit_text_scalar(core, st, buffer[i], timestamp);
            }
        } else if (translated != -1) {
            st->pending_high_surrogate = 0;
        }
    }
    if (role == TACTUS_ROLE_NONE || (uint32_t)role >= 256u) return;
    const uint32_t control_id = st->key_role_ids[(uint32_t)role];
    if (control_id == 0) return;
    const tactus_frame_entry entry = {
        .control_id = control_id,
        .value = press ? 1 : 0,
        .flags = 0,
    };
    (void)tactus_core_submit_frame(
        core, st->keyboard_token, timestamp, 0, &entry, 1);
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

static int win32_find_hid_by_device_id(
    win32_state *st, uint32_t device_id, win32_hid_device **out_device) {
    if (!st || device_id == 0) return -1;
    for (size_t i = 0; i < st->hid_count; ++i) {
        win32_hid_device *device = &st->hid_devices[i];
        if (device->token &&
            tactus_core_device_id(device->token) == device_id) {
            if (out_device) *out_device = device;
            return 0;
        }
    }
    return -1;
}

static int win32_output_scalar(
    tactus *core, uint32_t device_id, uint32_t output_id, int32_t value) {
    win32_state *st = core ? (win32_state *)core->backend : NULL;
    win32_hid_device *dev = NULL;
    if (win32_find_hid_by_device_id(st, device_id, &dev) != 0) return -1;
    if (!dev->file || dev->file == INVALID_HANDLE_VALUE ||
        !dev->file_writable) {
        return -1;
    }
    if (output_id == 0 || output_id > dev->output_count) return -1;
    win32_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACTUS_OUTPUT_KIND_LED) return -1;
    if (output->native_type != WIN32_NATIVE_HID_OUTPUT_LED &&
        output->native_type != WIN32_NATIVE_HID_FEATURE_LED) {
        return -1;
    }
    if (output->report_size == 0) return -1;
    BYTE *buffer = (BYTE *)calloc(output->report_size, 1);
    if (!buffer) return -1;
    if (output->report_id != 0) buffer[0] = output->report_id;
    const HIDP_REPORT_TYPE type =
        output->native_type == WIN32_NATIVE_HID_FEATURE_LED
            ? HidP_Feature : HidP_Output;
    const ULONG usage_value = value != 0 ? 1u : 0u;
    const NTSTATUS status = HidP_SetUsageValue(
        type, output->usage_page, output->link_collection, output->usage,
        usage_value, dev->preparsed, (PCHAR)buffer,
        (ULONG)output->report_size);
    int result = -1;
    if (status == HIDP_STATUS_SUCCESS) {
        const BOOLEAN ok = output->native_type == WIN32_NATIVE_HID_FEATURE_LED
            ? HidD_SetFeature(dev->file, buffer, (ULONG)output->report_size)
            : HidD_SetOutputReport(dev->file, buffer,
                                   (ULONG)output->report_size);
        if (ok) result = 0;
    }
    free(buffer);
    return result;
}

static int win32_output_report(
    tactus *core, uint32_t device_id, uint32_t output_id,
    const uint8_t *data, size_t size) {
    win32_state *st = core ? (win32_state *)core->backend : NULL;
    win32_hid_device *dev = NULL;
    if (win32_find_hid_by_device_id(st, device_id, &dev) != 0) return -1;
    if (!dev->file || dev->file == INVALID_HANDLE_VALUE ||
        !dev->file_writable) {
        return -1;
    }
    if (output_id == 0 || output_id > dev->output_count) return -1;
    win32_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACTUS_OUTPUT_KIND_OUTPUT_REPORT &&
        output->kind != TACTUS_OUTPUT_KIND_FEATURE_REPORT) {
        return -1;
    }
    if (!data || size == 0 || size != output->report_size) return -1;
    const BOOLEAN ok = output->kind == TACTUS_OUTPUT_KIND_FEATURE_REPORT
        ? HidD_SetFeature(dev->file, (PVOID)data, (ULONG)size)
        : HidD_SetOutputReport(dev->file, (PVOID)data, (ULONG)size);
    return ok ? 0 : -1;
}

typedef struct win32_xinput_button_spec {
    WORD mask;
    tactus_control_role role;
    const char *name;
} win32_xinput_button_spec;

static const win32_xinput_button_spec win32_xinput_buttons[14] = {
    { 0x1000u, TACTUS_ROLE_GAMEPAD_SOUTH, "A" },
    { 0x2000u, TACTUS_ROLE_GAMEPAD_EAST, "B" },
    { 0x4000u, TACTUS_ROLE_GAMEPAD_WEST, "X" },
    { 0x8000u, TACTUS_ROLE_GAMEPAD_NORTH, "Y" },
    { 0x0001u, TACTUS_ROLE_GAMEPAD_DPAD_UP, "D-Pad Up" },
    { 0x0002u, TACTUS_ROLE_GAMEPAD_DPAD_DOWN, "D-Pad Down" },
    { 0x0004u, TACTUS_ROLE_GAMEPAD_DPAD_LEFT, "D-Pad Left" },
    { 0x0008u, TACTUS_ROLE_GAMEPAD_DPAD_RIGHT, "D-Pad Right" },
    { 0x0100u, TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER, "Left Shoulder" },
    { 0x0200u, TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER, "Right Shoulder" },
    { 0x0010u, TACTUS_ROLE_GAMEPAD_START, "Start" },
    { 0x0020u, TACTUS_ROLE_GAMEPAD_SELECT, "Back" },
    { 0x0040u, TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON, "Left Stick" },
    { 0x0080u, TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON, "Right Stick" },
};

typedef struct win32_xinput_axis_spec {
    tactus_control_role role;
    const char *name;
    int32_t min;
    int32_t max;
} win32_xinput_axis_spec;

static const win32_xinput_axis_spec win32_xinput_axes[6] = {
    { TACTUS_ROLE_GAMEPAD_LEFT_STICK_X, "Left Stick X",
      -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_LEFT_STICK_Y, "Left Stick Y",
      -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_RIGHT_STICK_X, "Right Stick X",
      -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_RIGHT_STICK_Y, "Right Stick Y",
      -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER, "Left Trigger",
      0, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER, "Right Trigger",
      0, TACTUS_AXIS_FULL_SCALE },
};

static int win32_xinput_register(
    tactus *core, win32_xinput_device *dev) {
    tactus_control_desc controls[20];
    memset(controls, 0, sizeof(controls));
    for (size_t i = 0; i < 14; ++i) {
        controls[i] = (tactus_control_desc){
            .kind = TACTUS_CONTROL_KIND_BUTTON,
            .flags = 0,
            .role = win32_xinput_buttons[i].role,
            .usage_page = WIN32_HID_PAGE_BUTTON,
            .usage = (uint32_t)i + 1u,
            .native_type = WIN32_NATIVE_XINPUT,
            .native_code = win32_xinput_buttons[i].mask,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = win32_xinput_buttons[i].name,
            .unit = NULL,
        };
        dev->button_ids[i] = (uint32_t)i + 1u;
    }
    for (size_t i = 0; i < 6; ++i) {
        const int bipolar = win32_xinput_axes[i].min < 0;
        controls[14 + i] = (tactus_control_desc){
            .kind = TACTUS_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = bipolar ? (uint32_t)TACTUS_CONTROL_FLAG_BIPOLAR : 0u,
            .role = win32_xinput_axes[i].role,
            .usage_page = WIN32_HID_PAGE_GENERIC,
            .usage = (uint32_t)(WIN32_GD_X + i),
            .native_type = WIN32_NATIVE_XINPUT,
            .native_code = (uint32_t)i,
            .min_value = win32_xinput_axes[i].min,
            .max_value = win32_xinput_axes[i].max,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = win32_xinput_axes[i].name,
            .unit = NULL,
        };
        dev->axis_ids[i] = 14u + (uint32_t)i + 1u;
    }
    const tactus_output_desc rumble = {
        .kind = TACTUS_OUTPUT_KIND_RUMBLE,
        .flags = 0,
        .usage_page = 0,
        .usage = 0,
        .native_type = WIN32_NATIVE_XINPUT,
        .native_code = 0,
        .min_value = 0,
        .max_value = 65535,
        .report_size = 0,
        .name = "Rumble",
    };
    const tactus_device_desc device = {
        .class_flags = TACTUS_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 0x045Eu,
        .product_id = 0,
        .bus = 0,
        .name = "XInput Gamepad",
        .controls = controls,
        .control_count = 20,
        .max_contacts = 0,
        .outputs = &rumble,
        .output_count = 1,
    };
    dev->token = tactus_core_register_device(core, &device);
    return dev->token ? 0 : -1;
}

static void win32_xinput_unregister(
    tactus *core, win32_xinput_device *dev) {
    if (!dev) return;
    if (dev->token && core) {
        tactus_core_unregister_device(core, dev->token);
    }
    dev->token = NULL;
    dev->last_buttons = 0;
    for (size_t i = 0; i < 6; ++i) dev->last_axes[i] = 0;
    dev->has_state = 0;
    dev->rumble_deadline_ms = 0;
}

static int32_t win32_xinput_scale_stick(SHORT value) {
    int32_t v = (int32_t)value;
    if (v >= 0) {
        v = (int32_t)(((int64_t)v * TACTUS_AXIS_FULL_SCALE + 16383) / 32767);
    } else {
        v = (int32_t)(((int64_t)v * TACTUS_AXIS_FULL_SCALE - 16384) / 32768);
    }
    if (v > TACTUS_AXIS_FULL_SCALE) v = TACTUS_AXIS_FULL_SCALE;
    if (v < -TACTUS_AXIS_FULL_SCALE) v = -TACTUS_AXIS_FULL_SCALE;
    return v;
}

static int win32_xinput_sync(tactus *core, win32_state *st) {
    if (!core || !st || !st->xinput_get_state) return 0;
    int any_active = 0;
    const uint64_t now_ms = GetTickCount64();
    for (size_t i = 0; i < 4; ++i) {
        win32_xinput_device *dev = &st->xinput_devices[i];
        dev->index = (DWORD)i;
        win32_xinput_state state;
        memset(&state, 0, sizeof(state));
        const DWORD status = st->xinput_get_state((DWORD)i, &state);
        if (status != ERROR_SUCCESS) {
            if (dev->token) {
                if (st->xinput_set_state) {
                    const win32_xinput_vibration stop = { 0, 0 };
                    (void)st->xinput_set_state((DWORD)i, &stop);
                }
                win32_xinput_unregister(core, dev);
            }
            continue;
        }
        any_active = 1;
        if (!dev->token && win32_xinput_register(core, dev) != 0) {
            continue;
        }
        if (dev->rumble_deadline_ms != 0 &&
            now_ms >= dev->rumble_deadline_ms) {
            if (st->xinput_set_state) {
                const win32_xinput_vibration stop = { 0, 0 };
                (void)st->xinput_set_state((DWORD)i, &stop);
            }
            dev->rumble_deadline_ms = 0;
        }
        tactus_frame_entry entries[20];
        size_t count = 0;
        for (size_t b = 0; b < 14; ++b) {
            const int32_t value =
                (state.Gamepad.wButtons & win32_xinput_buttons[b].mask)
                    ? 1 : 0;
            const int32_t previous =
                (dev->last_buttons & win32_xinput_buttons[b].mask) ? 1 : 0;
            if (!dev->has_state || value != previous) {
                if (value != 0) {
                    entries[count++] = (tactus_frame_entry){
                        .control_id = dev->button_ids[b],
                        .value = value,
                        .flags = 0,
                    };
                } else if (dev->has_state) {
                    entries[count++] = (tactus_frame_entry){
                        .control_id = dev->button_ids[b],
                        .value = 0,
                        .flags = 0,
                    };
                }
            }
        }
        dev->last_buttons = state.Gamepad.wButtons;
        int32_t axes[6];
        axes[0] = win32_xinput_scale_stick(state.Gamepad.sThumbLX);
        axes[1] = win32_xinput_scale_stick(state.Gamepad.sThumbLY);
        axes[2] = win32_xinput_scale_stick(state.Gamepad.sThumbRX);
        axes[3] = win32_xinput_scale_stick(state.Gamepad.sThumbRY);
        axes[4] = (int32_t)state.Gamepad.bLeftTrigger *
            TACTUS_AXIS_FULL_SCALE / 255;
        axes[5] = (int32_t)state.Gamepad.bRightTrigger *
            TACTUS_AXIS_FULL_SCALE / 255;
        for (size_t a = 0; a < 6; ++a) {
            if (!dev->has_state || axes[a] != dev->last_axes[a]) {
                if (axes[a] != 0) {
                    entries[count++] = (tactus_frame_entry){
                        .control_id = dev->axis_ids[a],
                        .value = axes[a],
                        .flags = 0,
                    };
                } else if (dev->has_state) {
                    entries[count++] = (tactus_frame_entry){
                        .control_id = dev->axis_ids[a],
                        .value = 0,
                        .flags = 0,
                    };
                }
            }
            dev->last_axes[a] = axes[a];
        }
        if (count > 0) {
            (void)tactus_core_submit_frame(
                core, dev->token, tactus_now_ns(), 0, entries, count);
        }
        dev->has_state = 1;
    }
    return any_active;
}

typedef struct win32_winrt_button_spec {
    uint32_t mask;
    tactus_control_role role;
    const char *name;
} win32_winrt_button_spec;

static const win32_winrt_button_spec win32_winrt_buttons[18] = {
    { 0x0004u, TACTUS_ROLE_GAMEPAD_SOUTH, "A" },
    { 0x0008u, TACTUS_ROLE_GAMEPAD_EAST, "B" },
    { 0x0010u, TACTUS_ROLE_GAMEPAD_WEST, "X" },
    { 0x0020u, TACTUS_ROLE_GAMEPAD_NORTH, "Y" },
    { 0x0040u, TACTUS_ROLE_GAMEPAD_DPAD_UP, "D-Pad Up" },
    { 0x0080u, TACTUS_ROLE_GAMEPAD_DPAD_DOWN, "D-Pad Down" },
    { 0x0100u, TACTUS_ROLE_GAMEPAD_DPAD_LEFT, "D-Pad Left" },
    { 0x0200u, TACTUS_ROLE_GAMEPAD_DPAD_RIGHT, "D-Pad Right" },
    { 0x0400u, TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER, "Left Shoulder" },
    { 0x0800u, TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER, "Right Shoulder" },
    { 0x0001u, TACTUS_ROLE_GAMEPAD_START, "Menu" },
    { 0x0002u, TACTUS_ROLE_GAMEPAD_SELECT, "View" },
    { 0x1000u, TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON, "Left Stick" },
    { 0x2000u, TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON, "Right Stick" },
    { 0x4000u, TACTUS_ROLE_NONE, "Paddle 1" },
    { 0x8000u, TACTUS_ROLE_NONE, "Paddle 2" },
    { 0x10000u, TACTUS_ROLE_NONE, "Paddle 3" },
    { 0x20000u, TACTUS_ROLE_NONE, "Paddle 4" },
};

typedef struct win32_winrt_axis_spec {
    tactus_control_role role;
    const char *name;
    int32_t min;
    int32_t max;
} win32_winrt_axis_spec;

static const win32_winrt_axis_spec win32_winrt_axes[6] = {
    { TACTUS_ROLE_GAMEPAD_LEFT_STICK_X, "Left Stick X",
      -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_LEFT_STICK_Y, "Left Stick Y",
      -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_RIGHT_STICK_X, "Right Stick X",
      -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_RIGHT_STICK_Y, "Right Stick Y",
      -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER, "Left Trigger",
      0, TACTUS_AXIS_FULL_SCALE },
    { TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER, "Right Trigger",
      0, TACTUS_AXIS_FULL_SCALE },
};

static void *win32_winrt_vtbl(void *object) {
    void *vtbl = NULL;
    if (!object) return NULL;
    memcpy(&vtbl, object, sizeof(vtbl));
    return vtbl;
}

static ULONG win32_winrt_release(void *object) {
    if (!object) return 0;
    void *vtbl = win32_winrt_vtbl(object);
    if (!vtbl) return 0;
    const win32_winrt_inspectable_vtbl *methods =
        (const win32_winrt_inspectable_vtbl *)vtbl;
    return methods->Release(object);
}

static HRESULT win32_winrt_put_vibration(
    void *gamepad, double left, double right) {
    if (!gamepad) return E_FAIL;
    void *vtbl = win32_winrt_vtbl(gamepad);
    if (!vtbl) return E_FAIL;
    const win32_winrt_gamepad_vtbl *methods =
        (const win32_winrt_gamepad_vtbl *)vtbl;
    const win32_winrt_vibration vibration = {
        .left_motor = left,
        .right_motor = right,
        .left_trigger = 0.0,
        .right_trigger = 0.0,
    };
    return methods->put_Vibration(gamepad, vibration);
}

static int32_t win32_winrt_scale_stick(double value) {
    if (value > 1.0) value = 1.0;
    if (value < -1.0) value = -1.0;
    const double scaled = value * (double)TACTUS_AXIS_FULL_SCALE;
    return (int32_t)(scaled >= 0.0 ? scaled + 0.5 : scaled - 0.5);
}

static int32_t win32_winrt_scale_trigger(double value) {
    if (value < 0.0) value = 0.0;
    if (value > 1.0) value = 1.0;
    return (int32_t)(value * (double)TACTUS_AXIS_FULL_SCALE + 0.5);
}

static int win32_winrt_register(
    tactus *core, win32_winrt_device *dev) {
    tactus_control_desc controls[24];
    memset(controls, 0, sizeof(controls));
    for (size_t i = 0; i < 18; ++i) {
        controls[i] = (tactus_control_desc){
            .kind = TACTUS_CONTROL_KIND_BUTTON,
            .flags = 0,
            .role = win32_winrt_buttons[i].role,
            .usage_page = WIN32_HID_PAGE_BUTTON,
            .usage = (uint32_t)i + 1u,
            .native_type = WIN32_NATIVE_WINRT,
            .native_code = win32_winrt_buttons[i].mask,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = win32_winrt_buttons[i].name,
            .unit = NULL,
        };
        dev->button_ids[i] = (uint32_t)i + 1u;
    }
    for (size_t i = 0; i < 6; ++i) {
        const int bipolar = win32_winrt_axes[i].min < 0;
        controls[18 + i] = (tactus_control_desc){
            .kind = TACTUS_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = bipolar ? (uint32_t)TACTUS_CONTROL_FLAG_BIPOLAR : 0u,
            .role = win32_winrt_axes[i].role,
            .usage_page = WIN32_HID_PAGE_GENERIC,
            .usage = (uint32_t)(WIN32_GD_X + i),
            .native_type = WIN32_NATIVE_WINRT,
            .native_code = (uint32_t)i,
            .min_value = win32_winrt_axes[i].min,
            .max_value = win32_winrt_axes[i].max,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = win32_winrt_axes[i].name,
            .unit = NULL,
        };
        dev->axis_ids[i] = 18u + (uint32_t)i + 1u;
    }
    const tactus_output_desc rumble = {
        .kind = TACTUS_OUTPUT_KIND_RUMBLE,
        .flags = 0,
        .usage_page = 0,
        .usage = 0,
        .native_type = WIN32_NATIVE_WINRT,
        .native_code = 0,
        .min_value = 0,
        .max_value = 65535,
        .report_size = 0,
        .name = "Rumble",
    };
    const tactus_device_desc device = {
        .class_flags = TACTUS_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 0,
        .product_id = 0,
        .bus = 0,
        .name = "WinRT Gamepad",
        .controls = controls,
        .control_count = 24,
        .max_contacts = 0,
        .outputs = &rumble,
        .output_count = 1,
    };
    dev->token = tactus_core_register_device(core, &device);
    return dev->token ? 0 : -1;
}

static void win32_winrt_clear_device(
    tactus *core, win32_winrt_device *dev) {
    if (!dev) return;
    if (dev->token && core) {
        tactus_core_unregister_device(core, dev->token);
    }
    if (dev->gamepad) {
        (void)win32_winrt_put_vibration(dev->gamepad, 0.0, 0.0);
        (void)win32_winrt_release(dev->gamepad);
    }
    memset(dev, 0, sizeof(*dev));
}

static int win32_winrt_sync(tactus *core, win32_state *st) {
    if (!core || !st || !st->winrt_factory) return 0;
    void *factory_vtbl = win32_winrt_vtbl(st->winrt_factory);
    if (!factory_vtbl) return 0;
    const win32_winrt_gamepad_statics_vtbl *statics =
        (const win32_winrt_gamepad_statics_vtbl *)factory_vtbl;
    void *view = NULL;
    if (statics->get_Gamepads(st->winrt_factory, &view) < 0 || !view) {
        return 0;
    }
    void *view_vtbl = win32_winrt_vtbl(view);
    if (!view_vtbl) {
        (void)win32_winrt_release(view);
        return 0;
    }
    const win32_winrt_gamepad_view_vtbl *view_methods =
        (const win32_winrt_gamepad_view_vtbl *)view_vtbl;
    UINT32 size = 0;
    (void)view_methods->get_Size(view, &size);
    void *current[16];
    size_t current_count = 0;
    for (UINT32 i = 0; i < size; ++i) {
        void *gamepad = NULL;
        if (view_methods->GetAt(view, i, &gamepad) < 0 || !gamepad) {
            continue;
        }
        if (current_count < sizeof(current) / sizeof(current[0])) {
            current[current_count++] = gamepad;
        } else {
            (void)win32_winrt_release(gamepad);
        }
    }
    (void)win32_winrt_release(view);

    for (size_t i = 0; i < st->winrt_device_count;) {
        int present = 0;
        for (size_t j = 0; j < current_count; ++j) {
            if (st->winrt_devices[i].gamepad == current[j]) {
                present = 1;
                break;
            }
        }
        if (!present) {
            win32_winrt_clear_device(core, &st->winrt_devices[i]);
            --st->winrt_device_count;
            if (i != st->winrt_device_count) {
                st->winrt_devices[i] =
                    st->winrt_devices[st->winrt_device_count];
            }
            memset(
                &st->winrt_devices[st->winrt_device_count], 0,
                sizeof(st->winrt_devices[st->winrt_device_count]));
            continue;
        }
        ++i;
    }
    for (size_t i = 0; i < current_count; ++i) {
        void *gamepad = current[i];
        int existing = 0;
        for (size_t j = 0; j < st->winrt_device_count; ++j) {
            if (st->winrt_devices[j].gamepad == gamepad) {
                existing = 1;
                break;
            }
        }
        if (existing ||
            st->winrt_device_count >= WIN32_MAX_WINRT_DEVICES) {
            (void)win32_winrt_release(gamepad);
            continue;
        }
        win32_winrt_device *slot =
            &st->winrt_devices[st->winrt_device_count];
        memset(slot, 0, sizeof(*slot));
        slot->gamepad = gamepad;
        if (win32_winrt_register(core, slot) != 0) {
            win32_winrt_clear_device(core, slot);
            continue;
        }
        ++st->winrt_device_count;
    }

    const uint64_t now_ms = GetTickCount64();
    for (size_t i = 0; i < st->winrt_device_count; ++i) {
        win32_winrt_device *dev = &st->winrt_devices[i];
        if (!dev->gamepad || !dev->token) continue;
        if (dev->rumble_deadline_ms != 0 &&
            now_ms >= dev->rumble_deadline_ms) {
            (void)win32_winrt_put_vibration(dev->gamepad, 0.0, 0.0);
            dev->rumble_deadline_ms = 0;
        }
        void *gamepad_vtbl = win32_winrt_vtbl(dev->gamepad);
        if (!gamepad_vtbl) continue;
        const win32_winrt_gamepad_vtbl *gamepad_methods =
            (const win32_winrt_gamepad_vtbl *)gamepad_vtbl;
        win32_winrt_reading reading;
        memset(&reading, 0, sizeof(reading));
        if (gamepad_methods->GetCurrentReading(dev->gamepad, &reading) < 0) {
            continue;
        }
        tactus_frame_entry entries[24];
        size_t count = 0;
        const uint32_t buttons = (uint32_t)reading.buttons;
        for (size_t b = 0; b < 18; ++b) {
            const int32_t value =
                (buttons & win32_winrt_buttons[b].mask) ? 1 : 0;
            const int32_t previous =
                (dev->last_buttons & win32_winrt_buttons[b].mask) ? 1 : 0;
            if (!dev->has_state || value != previous) {
                if (value != 0) {
                    entries[count++] = (tactus_frame_entry){
                        .control_id = dev->button_ids[b],
                        .value = value,
                        .flags = 0,
                    };
                } else if (dev->has_state) {
                    entries[count++] = (tactus_frame_entry){
                        .control_id = dev->button_ids[b],
                        .value = 0,
                        .flags = 0,
                    };
                }
            }
        }
        dev->last_buttons = buttons;
        int32_t axes[6];
        axes[0] = win32_winrt_scale_stick(reading.left_thumb_x);
        axes[1] = win32_winrt_scale_stick(reading.left_thumb_y);
        axes[2] = win32_winrt_scale_stick(reading.right_thumb_x);
        axes[3] = win32_winrt_scale_stick(reading.right_thumb_y);
        axes[4] = win32_winrt_scale_trigger(reading.left_trigger);
        axes[5] = win32_winrt_scale_trigger(reading.right_trigger);
        for (size_t a = 0; a < 6; ++a) {
            if (!dev->has_state || axes[a] != dev->last_axes[a]) {
                if (axes[a] != 0) {
                    entries[count++] = (tactus_frame_entry){
                        .control_id = dev->axis_ids[a],
                        .value = axes[a],
                        .flags = 0,
                    };
                } else if (dev->has_state) {
                    entries[count++] = (tactus_frame_entry){
                        .control_id = dev->axis_ids[a],
                        .value = 0,
                        .flags = 0,
                    };
                }
            }
            dev->last_axes[a] = axes[a];
        }
        if (count > 0) {
            (void)tactus_core_submit_frame(
                core, dev->token, tactus_now_ns(), 0, entries, count);
        }
        dev->has_state = 1;
    }
    return 0;
}

static void win32_winrt_load(win32_state *st) {
    HMODULE module = LoadLibraryW(L"combase.dll");
    if (!module) return;
    win32_winrt_create_string_fn create_string =
        (win32_winrt_create_string_fn)(void *)GetProcAddress(
            module, "WindowsCreateString");
    win32_winrt_delete_string_fn delete_string =
        (win32_winrt_delete_string_fn)(void *)GetProcAddress(
            module, "WindowsDeleteString");
    win32_winrt_initialize_fn initialize =
        (win32_winrt_initialize_fn)(void *)GetProcAddress(
            module, "RoInitialize");
    win32_winrt_uninitialize_fn uninitialize =
        (win32_winrt_uninitialize_fn)(void *)GetProcAddress(
            module, "RoUninitialize");
    win32_winrt_get_activation_factory_fn get_factory =
        (win32_winrt_get_activation_factory_fn)(void *)GetProcAddress(
            module, "RoGetActivationFactory");
    if (!create_string || !delete_string || !initialize ||
        !uninitialize || !get_factory) {
        FreeLibrary(module);
        return;
    }
    HRESULT hr = initialize(1); /* RO_INIT_MULTITHREADED */
    if (hr < 0) {
        FreeLibrary(module);
        return;
    }
    static const wchar_t class_name[] = L"Windows.Gaming.Input.Gamepad";
    void *class_id = NULL;
    hr = create_string(
        class_name,
        (UINT32)(sizeof(class_name) / sizeof(class_name[0]) - 1u),
        &class_id);
    void *factory = NULL;
    if (hr >= 0 && class_id) {
        static const GUID gamepad_statics_iid = {
            0x8bbce529u, 0xd49cu, 0x39e9u,
            { 0x95u, 0x60u, 0xe4u, 0x7du, 0xdeu, 0x96u, 0xb7u, 0xc8u }
        };
        hr = get_factory(class_id, &gamepad_statics_iid, &factory);
        (void)delete_string(class_id);
    }
    if (hr < 0 || !factory) {
        uninitialize();
        FreeLibrary(module);
        return;
    }
    st->winrt_dll = module;
    st->winrt_create_string = create_string;
    st->winrt_delete_string = delete_string;
    st->winrt_initialize = initialize;
    st->winrt_uninitialize = uninitialize;
    st->winrt_get_factory = get_factory;
    st->winrt_initialized = 1;
    st->winrt_factory = factory;
    memset(st->winrt_devices, 0, sizeof(st->winrt_devices));
    st->winrt_device_count = 0;
}

static int win32_rumble(
    tactus *core, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms) {
    win32_state *st = core ? (win32_state *)core->backend : NULL;
    if (!st) return -1;
    if (st->xinput_set_state) {
        win32_xinput_device *found = NULL;
        for (size_t i = 0; i < 4; ++i) {
            win32_xinput_device *dev = &st->xinput_devices[i];
            if (dev->token &&
                tactus_core_device_id(dev->token) == device_id) {
                found = dev;
                break;
            }
        }
        if (found) {
            win32_xinput_vibration vibration;
            if (duration_ms == 0 || (low <= 0 && high <= 0)) {
                vibration.wLeftMotorSpeed = 0;
                vibration.wRightMotorSpeed = 0;
                found->rumble_deadline_ms = 0;
            } else {
                if (low < 0) low = 0;
                if (low > 65535) low = 65535;
                if (high < 0) high = 0;
                if (high > 65535) high = 65535;
                vibration.wLeftMotorSpeed = (WORD)low;
                vibration.wRightMotorSpeed = (WORD)high;
                found->rumble_deadline_ms =
                    GetTickCount64() + duration_ms;
            }
            return st->xinput_set_state(
                       found->index, &vibration) == ERROR_SUCCESS
                ? 0 : -1;
        }
    }
    for (size_t i = 0; i < st->winrt_device_count; ++i) {
        win32_winrt_device *dev = &st->winrt_devices[i];
        if (!dev->token || !dev->gamepad ||
            tactus_core_device_id(dev->token) != device_id) {
            continue;
        }
        double left = 0.0;
        double right = 0.0;
        if (duration_ms == 0 || (low <= 0 && high <= 0)) {
            dev->rumble_deadline_ms = 0;
        } else {
            if (low < 0) low = 0;
            if (low > 65535) low = 65535;
            if (high < 0) high = 0;
            if (high > 65535) high = 65535;
            left = (double)low / 65535.0;
            right = (double)high / 65535.0;
            dev->rumble_deadline_ms = GetTickCount64() + duration_ms;
        }
        return win32_winrt_put_vibration(
                   dev->gamepad, left, right) >= 0 ? 0 : -1;
    }
    return -1;
}

static void win32_xinput_load(win32_state *st) {
    static const wchar_t *const names[] = {
        L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        HMODULE module = LoadLibraryW(names[i]);
        if (!module) continue;
        FARPROC get_state = GetProcAddress(module, "XInputGetState");
        FARPROC set_state = GetProcAddress(module, "XInputSetState");
        if (get_state && set_state) {
            st->xinput_dll = module;
            st->xinput_get_state =
                (win32_xinput_get_state_fn)(void *)get_state;
            st->xinput_set_state =
                (win32_xinput_set_state_fn)(void *)set_state;
            break;
        }
        FreeLibrary(module);
    }
    for (size_t i = 0; i < 4; ++i) {
        memset(&st->xinput_devices[i], 0, sizeof(st->xinput_devices[i]));
        st->xinput_devices[i].index = (DWORD)i;
    }
}

static int win32_any_xinput_rumble(win32_state *st) {
    for (size_t i = 0; i < 4; ++i) {
        if (st->xinput_devices[i].rumble_deadline_ms != 0) return 1;
    }
    for (size_t i = 0; i < st->winrt_device_count; ++i) {
        if (st->winrt_devices[i].rumble_deadline_ms != 0) return 1;
    }
    return 0;
}

static void win32_stop(tactus *core) {
    if (!core) return;
    win32_state *st = (win32_state *)core->backend;
    if (!st) return;
    for (size_t i = 0; i < 4; ++i) {
        if (st->xinput_devices[i].token) {
            if (st->xinput_set_state) {
                const win32_xinput_vibration stop = { 0, 0 };
                (void)st->xinput_set_state((DWORD)i, &stop);
            }
            win32_xinput_unregister(core, &st->xinput_devices[i]);
        }
    }
    if (st->xinput_dll) FreeLibrary(st->xinput_dll);
    st->xinput_dll = NULL;
    st->xinput_get_state = NULL;
    st->xinput_set_state = NULL;
    for (size_t i = 0; i < st->winrt_device_count; ++i) {
        win32_winrt_clear_device(core, &st->winrt_devices[i]);
    }
    st->winrt_device_count = 0;
    if (st->winrt_factory) {
        (void)win32_winrt_release(st->winrt_factory);
        st->winrt_factory = NULL;
    }
    if (st->winrt_initialized && st->winrt_uninitialize) {
        st->winrt_uninitialize();
        st->winrt_initialized = 0;
    }
    if (st->winrt_dll) FreeLibrary(st->winrt_dll);
    st->winrt_dll = NULL;
    st->winrt_create_string = NULL;
    st->winrt_delete_string = NULL;
    st->winrt_initialize = NULL;
    st->winrt_uninitialize = NULL;
    st->winrt_get_factory = NULL;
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
        for (size_t j = 0; j < device->contact_count; ++j) {
            device->contacts[j].active = 0;
        }
    }
    for (size_t i = 0; i < 4; ++i) {
        st->xinput_devices[i].has_state = 0;
        st->xinput_devices[i].last_buttons = 0;
        for (size_t j = 0; j < 6; ++j) {
            st->xinput_devices[i].last_axes[j] = 0;
        }
    }
    for (size_t i = 0; i < st->winrt_device_count; ++i) {
        win32_winrt_device *device = &st->winrt_devices[i];
        device->has_state = 0;
        device->last_buttons = 0;
        for (size_t j = 0; j < 6; ++j) device->last_axes[j] = 0;
    }
    st->pending_high_surrogate = 0;
    memset(st->key_state, 0, sizeof(st->key_state));
}

static void win32_wait(tactus *core) {
    if (!core) return;
    win32_state *st = (win32_state *)core->backend;
    if (!st || !st->wake_event) return;
    for (;;) {
        if (tactus_internal_stopping(core)) return;
        if (st->xinput_get_state) {
            (void)win32_xinput_sync(core, st);
        }
        if (st->winrt_factory) {
            (void)win32_winrt_sync(core, st);
        }
        const HANDLE handles[1] = { st->wake_event };
        const DWORD timeout = (st->xinput_get_state || st->winrt_factory ||
                               win32_any_xinput_rumble(st)) ? 8u : INFINITE;
        const DWORD wait = MsgWaitForMultipleObjectsEx(
            1, handles, timeout, QS_ALLINPUT,
            MWMO_INPUTAVAILABLE);
        if (tactus_internal_stopping(core)) return;
        if (wait == WAIT_OBJECT_0) return;
        if (wait == WAIT_TIMEOUT) return;
        if (wait == WAIT_OBJECT_0 + 1) {
            MSG message;
            while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) return;
                TranslateMessage(&message);
                DispatchMessageW(&message);
                if (tactus_internal_stopping(core)) return;
            }
            if (st->xinput_get_state) {
                (void)win32_xinput_sync(core, st);
            }
            if (st->winrt_factory) {
                (void)win32_winrt_sync(core, st);
            }
            return;
        }
        if (wait == WAIT_FAILED) return;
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
    win32_xinput_load(st);
    if (st->xinput_get_state) {
        (void)win32_xinput_sync(core, st);
    }
    win32_winrt_load(st);
    if (st->winrt_factory) {
        (void)win32_winrt_sync(core, st);
    }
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
    .flags = TACTUS_CAP_HOTPLUG | TACTUS_CAP_CONTACTS |
        TACTUS_CAP_TEXT | TACTUS_CAP_OUTPUT,
    .start = win32_start,
    .stop = win32_stop,
    .wake = win32_wake,
    .flush = win32_flush,
    .wait = win32_wait,
    .output_scalar = win32_output_scalar,
    .rumble = win32_rumble,
    .output_report = win32_output_report,
};
