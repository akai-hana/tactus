/* SPDX-License-Identifier: MPL-2.0 */
/* Shared internal declarations for the split tactus_win32 implementation. */
#ifndef TACTUS_WIN32_INTERNAL_H
#define TACTUS_WIN32_INTERNAL_H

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
 * belong to the host. Raw Input cannot query current HID report state, so the
 * backend does not advertise TACT_FEATURE_STATE_QUERY; capture-entry flush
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
 * TACT_FEATURE_GESTURES is not advertised.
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
#include "tactus_backend_util.h"
#include "tactus_gamepad.h"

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
    tact_control_kind kind;
    uint32_t flags;
    tact_control_role role;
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
    tact_output_kind kind;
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
    const tact_host *host;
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

/* Cross-file backend helper declarations. */
tact_control_role tactus_win32_mouse_button_to_role(unsigned flag);
tact_control_role win32_vkey_to_role(unsigned vkey);
tact_control_role tactus_win32_raw_key_role( unsigned vkey, unsigned make_code, unsigned flags);
uint32_t win32_role_to_hid_keyboard_usage(tact_control_role role);
tact_control_role win32_hid_consumer_usage_to_role(uint32_t usage);
tact_control_role win32_hid_button_role( uint32_t class_flags, uint32_t usage_page, uint32_t usage);
uint32_t win32_hid_top_level_class(USAGE page, USAGE usage);
const char *win32_hid_class_label(uint32_t class_flags);
tact_control_role win32_hid_axis_role( uint32_t class_flags, uint32_t usage_page, uint32_t usage);
int win32_hid_is_generic_axis(uint32_t usage);
int win32_hid_is_digitizer_axis(uint32_t usage);
int win32_hid_is_digitizer_button(uint32_t usage);
void win32_hid_note_contact_cap( win32_hid_device *dev, uint32_t class_flags, uint32_t usage_page, uint32_t usage, uint16_t link_collection, uint8_t report_id);
int win32_hid_parse_button_caps( win32_hid_device *dev, uint32_t class_flags, const HIDP_CAPS *caps);
int win32_hid_add_value_control( win32_hid_device *dev, uint32_t class_flags, const HIDP_VALUE_CAPS *cap, uint32_t usage);
int win32_hid_parse_value_caps( win32_hid_device *dev, uint32_t class_flags, const HIDP_CAPS *caps);
int win32_hid_add_output( win32_hid_device *dev, tact_output_kind kind, uint32_t native_type, uint8_t report_id, uint16_t link_collection, uint32_t usage_page, uint32_t usage, uint32_t report_size, int32_t min_value, int32_t max_value, const char *name);
int win32_hid_parse_led_caps( win32_hid_device *dev, HIDP_REPORT_TYPE report_type, uint32_t native_type, uint16_t cap_count, uint32_t report_size);
int win32_hid_parse_output_caps( win32_hid_device *dev, const HIDP_CAPS *caps);
wchar_t *win32_wcsdup(const wchar_t *text);
int win32_utf16_to_utf8( const wchar_t *source, char *destination, size_t destination_capacity);
void win32_hid_free_device( const tact_host *host, win32_hid_device *dev, int unregister_device);
const char *win32_hid_kind_name(tact_control_kind kind);
int win32_hid_register( const tact_host *host, win32_hid_device *dev, uint32_t class_flags, uint32_t vendor_id, uint32_t product_id, const char *name);
int win32_hid_open( const tact_host *host, HANDLE raw_handle, const wchar_t *path, win32_hid_device *dev);
int win32_hid_control_value( const win32_hid_control *control, ULONG raw, int32_t *out);
int win32_hid_frame_add( win32_hid_device *dev, uint32_t control_id, int32_t value);
void win32_hid_record_stateful( win32_hid_device *dev, win32_hid_control *control, int32_t value);
int win32_hid_query_usage_raw( win32_hid_device *dev, uint32_t page, uint32_t usage, uint16_t link_collection, int report_id, const BYTE *report_data, UINT report_size, ULONG *out_raw);
int win32_hid_query_contact_value( win32_hid_device *dev, uint32_t page, uint32_t usage, uint16_t link_collection, int report_id, const BYTE *report_data, UINT report_size, int32_t *out_value);
int win32_hid_query_contact_flag( win32_hid_device *dev, uint32_t usage, uint16_t link_collection, int report_id, const BYTE *report_data, UINT report_size, int *out_present);
void win32_hid_submit_contact( const tact_host *host, win32_hid_device *dev, uint64_t timestamp, uint32_t contact_id, tact_contact_phase phase, tact_contact_tool tool, int32_t x, int32_t y, int32_t pressure, int32_t tilt_x, int32_t tilt_y);
void win32_hid_process_contacts( const tact_host *host, win32_hid_device *dev, uint8_t report_id, const BYTE *report_data, UINT report_size, uint64_t timestamp);
void win32_hid_process_report( const tact_host *host, win32_state *st, win32_hid_device *dev, const BYTE *report_data, UINT report_size, uint64_t timestamp);
void win32_hid_handle_raw( const tact_host *host, win32_state *st, win32_hid_device *dev, const RAWHID *hid);
int win32_hid_reserve(win32_state *st, size_t needed);
wchar_t *win32_raw_device_path(HANDLE handle);
win32_hid_device *win32_find_hid_by_handle( win32_state *st, HANDLE raw_handle);
void win32_hid_rescan(const tact_host *host, win32_state *st);
int win32_register_standard_devices( const tact_host *host, win32_state *st);
void win32_handle_mouse( const tact_host *host, win32_state *st, const RAWMOUSE *mouse);
void win32_submit_text_scalar( const tact_host *host, win32_state *st, WCHAR unit, uint64_t timestamp);
void win32_update_key_state( win32_state *st, const RAWKEYBOARD *keyboard, int down);
void win32_handle_keyboard( const tact_host *host, win32_state *st, const RAWKEYBOARD *keyboard);
const RAWINPUT *win32_read_raw_input( win32_state *st, HRAWINPUT raw_handle);
void win32_handle_raw_input( const tact_host *host, win32_state *st, HRAWINPUT raw_handle);
LRESULT CALLBACK win32_window_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
int win32_register_raw(win32_state *st);
void win32_unregister_raw(win32_state *st);
int win32_find_hid_by_device_id( win32_state *st, uint32_t device_id, win32_hid_device **out_device);
int win32_output_scalar( void *state, uint32_t device_id, uint32_t output_id, int32_t value);
int win32_output_report( void *state, uint32_t device_id, uint32_t output_id, const uint8_t *data, size_t size);
int win32_xinput_register( const tact_host *host, win32_xinput_device *dev);
void win32_xinput_unregister( const tact_host *host, win32_xinput_device *dev);
int32_t win32_xinput_scale_stick(SHORT value);
int win32_xinput_sync(const tact_host *host, win32_state *st);
void *win32_winrt_vtbl(void *object);
ULONG win32_winrt_release(void *object);
HRESULT win32_winrt_put_vibration( void *gamepad, double left, double right);
int32_t win32_winrt_scale_stick(double value);
int32_t win32_winrt_scale_trigger(double value);
int win32_winrt_register( const tact_host *host, win32_winrt_device *dev);
void win32_winrt_clear_device( const tact_host *host, win32_winrt_device *dev);
int win32_winrt_sync(const tact_host *host, win32_state *st);
void win32_winrt_load(win32_state *st);
int win32_rumble( void *state, uint32_t device_id, int32_t low, int32_t high, uint32_t duration_ms);
void win32_xinput_load(win32_state *st);
int win32_any_xinput_rumble(win32_state *st);
void win32_stop(void *state);
void win32_wake(void *state);
void win32_flush(void *state);
void win32_wait(void *state, int timeout_ms);
int win32_start( const tact_host *host, void **state, char *err, size_t err_cap);

#endif /* TACTUS_WIN32_INTERNAL_H */
