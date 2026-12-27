/* SPDX-License-Identifier: MPL-2.0 */
/* tactus_win32.c split: winrt concern. */
#include "tactus_win32_internal.h"


typedef struct win32_winrt_button_spec {
    uint32_t mask;
    tact_control_role role;
    const char *name;
} win32_winrt_button_spec;

static const win32_winrt_button_spec win32_winrt_buttons[18] = {
    { 0x0004u, TACT_ROLE_GAMEPAD_SOUTH, "A" },
    { 0x0008u, TACT_ROLE_GAMEPAD_EAST, "B" },
    { 0x0010u, TACT_ROLE_GAMEPAD_WEST, "X" },
    { 0x0020u, TACT_ROLE_GAMEPAD_NORTH, "Y" },
    { 0x0040u, TACT_ROLE_GAMEPAD_DPAD_UP, "D-Pad Up" },
    { 0x0080u, TACT_ROLE_GAMEPAD_DPAD_DOWN, "D-Pad Down" },
    { 0x0100u, TACT_ROLE_GAMEPAD_DPAD_LEFT, "D-Pad Left" },
    { 0x0200u, TACT_ROLE_GAMEPAD_DPAD_RIGHT, "D-Pad Right" },
    { 0x0400u, TACT_ROLE_GAMEPAD_LEFT_SHOULDER, "Left Shoulder" },
    { 0x0800u, TACT_ROLE_GAMEPAD_RIGHT_SHOULDER, "Right Shoulder" },
    { 0x0001u, TACT_ROLE_GAMEPAD_START, "Menu" },
    { 0x0002u, TACT_ROLE_GAMEPAD_SELECT, "View" },
    { 0x1000u, TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON, "Left Stick" },
    { 0x2000u, TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON, "Right Stick" },
    { 0x4000u, TACT_ROLE_NONE, "Paddle 1" },
    { 0x8000u, TACT_ROLE_NONE, "Paddle 2" },
    { 0x10000u, TACT_ROLE_NONE, "Paddle 3" },
    { 0x20000u, TACT_ROLE_NONE, "Paddle 4" },
};

typedef struct win32_winrt_axis_spec {
    tact_control_role role;
    const char *name;
    int32_t min;
    int32_t max;
} win32_winrt_axis_spec;

static const win32_winrt_axis_spec win32_winrt_axes[6] = {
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

void *win32_winrt_vtbl(void *object) {
    void *vtbl = NULL;
    if (!object) return NULL;
    memcpy(&vtbl, object, sizeof(vtbl));
    return vtbl;
}

ULONG win32_winrt_release(void *object) {
    if (!object) return 0;
    void *vtbl = win32_winrt_vtbl(object);
    if (!vtbl) return 0;
    const win32_winrt_inspectable_vtbl *methods =
        (const win32_winrt_inspectable_vtbl *)vtbl;
    return methods->Release(object);
}

HRESULT win32_winrt_put_vibration(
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

int32_t win32_winrt_scale_stick(double value) {
    if (value > 1.0) value = 1.0;
    if (value < -1.0) value = -1.0;
    const double scaled = value * (double)TACT_AXIS_FULL_SCALE;
    return (int32_t)(scaled >= 0.0 ? scaled + 0.5 : scaled - 0.5);
}

int32_t win32_winrt_scale_trigger(double value) {
    if (value < 0.0) value = 0.0;
    if (value > 1.0) value = 1.0;
    return (int32_t)(value * (double)TACT_AXIS_FULL_SCALE + 0.5);
}

int win32_winrt_register(
    const tact_host *host, win32_winrt_device *dev) {
    tactus_control_desc controls[24];
    memset(controls, 0, sizeof(controls));
    for (size_t i = 0; i < 18; ++i) {
        controls[i] = (tactus_control_desc){
            .kind = TACT_CONTROL_KIND_BUTTON,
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
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = bipolar ? (uint32_t)TACT_CONTROL_FLAG_BIPOLAR : 0u,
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
        .kind = TACT_OUTPUT_KIND_RUMBLE,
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
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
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
    dev->token = tactus_backend_register_device(host, &device);
    return dev->token ? 0 : -1;
}

void win32_winrt_clear_device(
    const tact_host *host, win32_winrt_device *dev) {
    if (!dev) return;
    if (dev->token && host) {
        tactus_backend_unregister_device(host, dev->token);
    }
    if (dev->gamepad) {
        (void)win32_winrt_put_vibration(dev->gamepad, 0.0, 0.0);
        (void)win32_winrt_release(dev->gamepad);
    }
    memset(dev, 0, sizeof(*dev));
}

int win32_winrt_sync(const tact_host *host, win32_state *st) {
    if (!host || !st || !st->winrt_factory) return 0;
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
            win32_winrt_clear_device(host, &st->winrt_devices[i]);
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
        if (win32_winrt_register(host, slot) != 0) {
            win32_winrt_clear_device(host, slot);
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
            (void)tactus_backend_submit_frame(
                host, dev->token, tactus_backend_now_ns(host), 0, entries, count);
        }
        dev->has_state = 1;
    }
    return 0;
}

void win32_winrt_load(win32_state *st) {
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
