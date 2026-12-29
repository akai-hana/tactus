/* SPDX-License-Identifier: MPL-2.0 */
/* Windows XInput gamepad adapter: registration, polling, and rumble. */
#include "tactus_win32_internal.h"

static const tactus_gamepad_button_spec win32_xinput_buttons[14] = {
    { 0x1000u, TACT_ROLE_GAMEPAD_SOUTH, "A" },
    { 0x2000u, TACT_ROLE_GAMEPAD_EAST, "B" },
    { 0x4000u, TACT_ROLE_GAMEPAD_WEST, "X" },
    { 0x8000u, TACT_ROLE_GAMEPAD_NORTH, "Y" },
    { 0x0001u, TACT_ROLE_GAMEPAD_DPAD_UP, "D-Pad Up" },
    { 0x0002u, TACT_ROLE_GAMEPAD_DPAD_DOWN, "D-Pad Down" },
    { 0x0004u, TACT_ROLE_GAMEPAD_DPAD_LEFT, "D-Pad Left" },
    { 0x0008u, TACT_ROLE_GAMEPAD_DPAD_RIGHT, "D-Pad Right" },
    { 0x0100u, TACT_ROLE_GAMEPAD_LEFT_SHOULDER, "Left Shoulder" },
    { 0x0200u, TACT_ROLE_GAMEPAD_RIGHT_SHOULDER, "Right Shoulder" },
    { 0x0010u, TACT_ROLE_GAMEPAD_START, "Start" },
    { 0x0020u, TACT_ROLE_GAMEPAD_SELECT, "Back" },
    { 0x0040u, TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON, "Left Stick" },
    { 0x0080u, TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON, "Right Stick" },
};

static const tactus_gamepad_axis_spec win32_xinput_axes[6] = {
    { TACT_ROLE_GAMEPAD_LEFT_STICK_X, "Left Stick X",
      -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_LEFT_STICK_Y, "Left Stick Y",
      -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_RIGHT_STICK_X, "Right Stick X",
      -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_RIGHT_STICK_Y, "Right Stick Y",
      -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_LEFT_TRIGGER, "Left Trigger",
      0, TACT_AXIS_FULL_SCALE },
    { TACT_ROLE_GAMEPAD_RIGHT_TRIGGER, "Right Trigger",
      0, TACT_AXIS_FULL_SCALE },
};

static const tactus_gamepad_layout win32_xinput_layout = {
    .native_type = WIN32_NATIVE_XINPUT,
    .vendor_id = 0x045Eu,
    .device_name = "XInput Gamepad",
    .button_name = "XInput Button",
    .axis_name = "XInput Axis",
    .buttons = win32_xinput_buttons,
    .button_count = 14,
    .axes = win32_xinput_axes,
    .axis_count = 6,
    .button_usage_page = WIN32_HID_PAGE_BUTTON,
    .axis_usage_page = WIN32_HID_PAGE_GENERIC,
    .axis_usage_base = WIN32_GD_X,
    .axis_usage_indexed = 1,
    .rumble_max = 65535,
};

int win32_xinput_register(
    const tact_host *host, win32_xinput_device *dev) {
    return tactus_gamepad_register_layout(
        host, &win32_xinput_layout, &dev->token,
        dev->button_ids, dev->axis_ids);
}

void win32_xinput_unregister(
    const tact_host *host, win32_xinput_device *dev) {
    if (!dev) return;
    if (dev->token && host) {
        tactus_backend_unregister_device(host, dev->token);
    }
    dev->token = NULL;
    dev->last_buttons = 0;
    for (size_t i = 0; i < 6; ++i) dev->last_axes[i] = 0;
    dev->has_state = 0;
    dev->rumble_deadline_ms = 0;
}

int32_t win32_xinput_scale_stick(SHORT value) {
    int32_t v = (int32_t)value;
    if (v >= 0) {
        v = (int32_t)(((int64_t)v * TACT_AXIS_FULL_SCALE + 16383) / 32767);
    } else {
        v = (int32_t)(((int64_t)v * TACT_AXIS_FULL_SCALE - 16384) / 32768);
    }
    if (v > TACT_AXIS_FULL_SCALE) v = TACT_AXIS_FULL_SCALE;
    if (v < -TACT_AXIS_FULL_SCALE) v = -TACT_AXIS_FULL_SCALE;
    return v;
}

int win32_xinput_sync(const tact_host *host, win32_state *st) {
    if (!host || !st || !st->xinput_get_state) return 0;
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
                win32_xinput_unregister(host, dev);
            }
            continue;
        }
        any_active = 1;
        if (!dev->token && win32_xinput_register(host, dev) != 0) {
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
        uint32_t button_masks[14];
        for (size_t b = 0; b < 14; ++b) {
            button_masks[b] = win32_xinput_buttons[b].mask;
        }
        int32_t axes[6];
        axes[0] = win32_xinput_scale_stick(state.Gamepad.sThumbLX);
        axes[1] = win32_xinput_scale_stick(state.Gamepad.sThumbLY);
        axes[2] = win32_xinput_scale_stick(state.Gamepad.sThumbRX);
        axes[3] = win32_xinput_scale_stick(state.Gamepad.sThumbRY);
        axes[4] = (int32_t)state.Gamepad.bLeftTrigger *
            TACT_AXIS_FULL_SCALE / 255;
        axes[5] = (int32_t)state.Gamepad.bRightTrigger *
            TACT_AXIS_FULL_SCALE / 255;
        tactus_frame_entry entries[20];
        const size_t count = tactus_gamepad_diff_state(
            entries, 20, button_masks, dev->button_ids, 14,
            state.Gamepad.wButtons, &dev->last_buttons,
            axes, dev->axis_ids, 6, dev->last_axes, dev->has_state);
        if (count > 0) {
            (void)tactus_backend_submit_frame(
                host, dev->token, tactus_backend_now_ns(host), 0, entries, count);
        }
        dev->has_state = 1;
    }
    return any_active;
}

void win32_xinput_load(win32_state *st) {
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

int win32_any_xinput_rumble(win32_state *st) {
    for (size_t i = 0; i < 4; ++i) {
        if (st->xinput_devices[i].rumble_deadline_ms != 0) return 1;
    }
    for (size_t i = 0; i < st->winrt_device_count; ++i) {
        if (st->winrt_devices[i].rumble_deadline_ms != 0) return 1;
    }
    return 0;
}
