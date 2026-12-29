/* SPDX-License-Identifier: MPL-2.0 */
/* Windows Raw Input message handling and device changes. */
#include "tactus_win32_internal.h"


/* ------------------------------------------------------------------------- */
/* Canonical raw mouse and keyboard aggregates.                              */

int win32_register_standard_devices(
    const tact_host *host, win32_state *st) {
    static const struct {
        uint32_t id;
        uint32_t role;
        uint32_t usage;
        const char *name;
        const char *unit;
    } pointer_specs[9] = {
        { WIN32_PTR_X, TACT_ROLE_POINTER_X, WIN32_GD_X,
          "Pointer X", "count" },
        { WIN32_PTR_Y, TACT_ROLE_POINTER_Y, WIN32_GD_Y,
          "Pointer Y", "count" },
        { WIN32_PTR_WHEEL_X, TACT_ROLE_WHEEL_X, 0,
          "Horizontal Wheel", "120 per detent" },
        { WIN32_PTR_WHEEL_Y, TACT_ROLE_WHEEL_Y, WIN32_GD_WHEEL,
          "Wheel Y", "120 per detent" },
        { WIN32_PTR_BUTTON_LEFT, TACT_ROLE_POINTER_BUTTON_LEFT, 1,
          "Left Button", NULL },
        { WIN32_PTR_BUTTON_RIGHT, TACT_ROLE_POINTER_BUTTON_RIGHT, 2,
          "Right Button", NULL },
        { WIN32_PTR_BUTTON_MIDDLE, TACT_ROLE_POINTER_BUTTON_MIDDLE, 3,
          "Middle Button", NULL },
        { WIN32_PTR_BUTTON_BACK, TACT_ROLE_POINTER_BUTTON_BACK, 4,
          "Back Button", NULL },
        { WIN32_PTR_BUTTON_FORWARD, TACT_ROLE_POINTER_BUTTON_FORWARD, 5,
          "Forward Button", NULL },
    };
    tactus_control_desc pointer_controls[9];
    memset(pointer_controls, 0, sizeof(pointer_controls));
    for (size_t i = 0; i < 9; ++i) {
        const int is_button = i >= 4;
        pointer_controls[i] = (tactus_control_desc){
            .kind = is_button
                ? TACT_CONTROL_KIND_BUTTON
                : TACT_CONTROL_KIND_RELATIVE_AXIS,
            .flags = 0,
            .role = (tact_control_role)pointer_specs[i].role,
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
        .class_flags = TACT_DEVICE_CLASS_POINTER,
        .vendor_id = 0,
        .product_id = 0,
        .bus = 0,
        .name = "Windows Raw Mouse",
        .controls = pointer_controls,
        .control_count = 9,
    };
    st->pointer_token = tactus_backend_register_device(host, &pointer_device);
    if (!st->pointer_token) return -1;

    enum {
        KEY_ROLE_COUNT =
            (int)TACT_ROLE_KEY_MENU - (int)TACT_ROLE_KEY_A + 1
    };
    tactus_control_desc key_controls[KEY_ROLE_COUNT];
    char key_names[KEY_ROLE_COUNT][32];
    memset(key_controls, 0, sizeof(key_controls));
    memset(key_names, 0, sizeof(key_names));
    uint32_t key_count = 0;
    for (uint32_t offset = 0; offset < (uint32_t)KEY_ROLE_COUNT; ++offset) {
        const tact_control_role role =
            (tact_control_role)((int)TACT_ROLE_KEY_A + (int)offset);
        const uint32_t usage = win32_role_to_hid_keyboard_usage(role);
        if (usage == 0) continue;
        const uint32_t id = key_count + 1u;
        snprintf(key_names[key_count], sizeof(key_names[key_count]),
                 "Keyboard Usage 0x%02X", (unsigned)usage);
        key_controls[key_count] = (tactus_control_desc){
            .kind = TACT_CONTROL_KIND_BUTTON,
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
        .class_flags = TACT_DEVICE_CLASS_KEYBOARD,
        .vendor_id = 0,
        .product_id = 0,
        .bus = 0,
        .name = "Windows Raw Keyboard",
        .controls = key_controls,
        .control_count = key_count,
    };
    st->keyboard_token = tactus_backend_register_device(host, &keyboard_device);
    if (!st->keyboard_token) {
        tactus_backend_unregister_device(host, st->pointer_token);
        st->pointer_token = NULL;
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Raw input handling and Win32 event loop.                                  */

void win32_handle_mouse(
    const tact_host *host, win32_state *st, const RAWMOUSE *mouse) {
    if (!st->pointer_token || !mouse) return;
    tactus_frame_entry entries[16];
    size_t count = 0;
    const uint64_t timestamp = tactus_backend_now_ns(host);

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
    (void)tactus_backend_submit_frame(
        host, st->pointer_token, timestamp, 0, entries, count);
}

void win32_handle_keyboard(
    const tact_host *host, win32_state *st, const RAWKEYBOARD *keyboard) {
    if (!st->keyboard_token || !keyboard) return;
    if (keyboard->VKey == 0 || keyboard->VKey == 0xFF) return;
    const uint64_t timestamp = tactus_backend_now_ns(host);
    const int press = (keyboard->Flags & RI_KEY_BREAK) == 0;
    const tact_control_role role = tactus_win32_raw_key_role(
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
                win32_submit_text_scalar(host, st, buffer[i], timestamp);
            }
        } else if (translated != -1) {
            st->pending_high_surrogate = 0;
        }
    }
    if (role == TACT_ROLE_NONE || (uint32_t)role >= 256u) return;
    const uint32_t control_id = st->key_role_ids[(uint32_t)role];
    if (control_id == 0) return;
    const tactus_frame_entry entry = {
        .control_id = control_id,
        .value = press ? 1 : 0,
        .flags = 0,
    };
    (void)tactus_backend_submit_frame(
        host, st->keyboard_token, timestamp, 0, &entry, 1);
}

const RAWINPUT *win32_read_raw_input(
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

void win32_handle_raw_input(
    const tact_host *host, win32_state *st, HRAWINPUT raw_handle) {
    const RAWINPUT *raw = win32_read_raw_input(st, raw_handle);
    if (!raw) return;
    if (raw->header.dwType == RIM_TYPEMOUSE) {
        win32_handle_mouse(host, st, &raw->data.mouse);
    } else if (raw->header.dwType == RIM_TYPEKEYBOARD) {
        win32_handle_keyboard(host, st, &raw->data.keyboard);
    } else if (raw->header.dwType == RIM_TYPEHID) {
        win32_hid_device *device =
            win32_find_hid_by_handle(st, raw->header.hDevice);
        if (!device) {
            win32_hid_rescan(host, st);
            device = win32_find_hid_by_handle(st, raw->header.hDevice);
        }
        if (device) {
            win32_hid_handle_raw(host, st, device, &raw->data.hid);
        }
    }
}

LRESULT CALLBACK win32_window_proc(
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
        if (st && st->host) {
            win32_handle_raw_input(st->host, st, (HRAWINPUT)lp);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (msg == WM_INPUT_DEVICE_CHANGE) {
        (void)wp;
        (void)lp;
        if (st && st->host) {
            win32_hid_rescan(st->host, st);
        }
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (st) st->hwnd = NULL;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int win32_register_raw(win32_state *st) {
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

void win32_unregister_raw(win32_state *st) {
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
