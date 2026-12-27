/* SPDX-License-Identifier: MPL-2.0 */
/* tactus_win32.c split: xinput concern. */
#include "tactus_win32_internal.h"


typedef struct win32_xinput_button_spec {
    WORD mask;
    tact_control_role role;
    const char *name;
} win32_xinput_button_spec;

static const win32_xinput_button_spec win32_xinput_buttons[14] = {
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

typedef struct win32_xinput_axis_spec {
    tact_control_role role;
    const char *name;
    int32_t min;
    int32_t max;
} win32_xinput_axis_spec;

static const win32_xinput_axis_spec win32_xinput_axes[6] = {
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

int win32_xinput_register(
    const tact_host *host, win32_xinput_device *dev) {
    tactus_control_desc controls[20];
    memset(controls, 0, sizeof(controls));
    for (size_t i = 0; i < 14; ++i) {
        controls[i] = (tactus_control_desc){
            .kind = TACT_CONTROL_KIND_BUTTON,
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
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = bipolar ? (uint32_t)TACT_CONTROL_FLAG_BIPOLAR : 0u,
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
        .kind = TACT_OUTPUT_KIND_RUMBLE,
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
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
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
    dev->token = tactus_backend_register_device(host, &device);
    return dev->token ? 0 : -1;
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
            TACT_AXIS_FULL_SCALE / 255;
        axes[5] = (int32_t)state.Gamepad.bRightTrigger *
            TACT_AXIS_FULL_SCALE / 255;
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
