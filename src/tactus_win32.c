/* SPDX-License-Identifier: MPL-2.0 */
/* Windows backend lifecycle, event loop, and host callbacks. */
#include "tactus_win32_internal.h"


void win32_stop(void *state) {
    win32_state *st = (win32_state *)state;
    if (!st) return;
    const tact_host *host = st->host;
    for (size_t i = 0; i < 4; ++i) {
        if (st->xinput_devices[i].token) {
            if (st->xinput_set_state) {
                const win32_xinput_vibration stop = { 0, 0 };
                (void)st->xinput_set_state((DWORD)i, &stop);
            }
            win32_xinput_unregister(host, &st->xinput_devices[i]);
        }
    }
    if (st->xinput_dll) FreeLibrary(st->xinput_dll);
    st->xinput_dll = NULL;
    st->xinput_get_state = NULL;
    st->xinput_set_state = NULL;
    for (size_t i = 0; i < st->winrt_device_count; ++i) {
        win32_winrt_clear_device(host, &st->winrt_devices[i]);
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
        win32_hid_free_device(host, &st->hid_devices[i], 1);
    }
    free(st->hid_devices);
    st->hid_devices = NULL;
    st->hid_count = 0;
    st->hid_capacity = 0;
    if (st->keyboard_token) {
        tactus_backend_unregister_device(host, st->keyboard_token);
        st->keyboard_token = NULL;
    }
    if (st->pointer_token) {
        tactus_backend_unregister_device(host, st->pointer_token);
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
}

void win32_wake(void *state) {
    win32_state *st = (win32_state *)state;
    if (st && st->wake_event) SetEvent(st->wake_event);
}

void win32_flush(void *state) {
    win32_state *st = (win32_state *)state;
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

void win32_wait(void *state, int timeout_ms) {
    win32_state *st = (win32_state *)state;
    if (!st || !st->wake_event) return;
    const tact_host *host = st->host;
    const int finite = timeout_ms >= 0;
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        if (tactus_backend_stopping(st->host)) return;
        if (st->xinput_get_state) {
            (void)win32_xinput_sync(host, st);
        }
        if (st->winrt_factory) {
            (void)win32_winrt_sync(host, st);
        }
        const int periodic = st->xinput_get_state || st->winrt_factory ||
            win32_any_xinput_rumble(st);
        DWORD timeout = periodic ? 8u : INFINITE;
        if (finite) {
            const ULONGLONG elapsed = GetTickCount64() - start;
            if (elapsed >= timeout_ms) return;
            const ULONGLONG remaining = (ULONGLONG)timeout_ms - elapsed;
            timeout = remaining < (ULONGLONG)timeout
                ? (DWORD)remaining : timeout;
        }
        const HANDLE handles[1] = { st->wake_event };
        const DWORD wait = MsgWaitForMultipleObjectsEx(
            1, handles, timeout, QS_ALLINPUT,
            MWMO_INPUTAVAILABLE);
        if (tactus_backend_stopping(st->host)) return;
        if (wait == WAIT_OBJECT_0) return;
        if (wait == WAIT_TIMEOUT) {
            if (!finite) return;
            if (GetTickCount64() - start >= timeout_ms) return;
            continue;
        }
        if (wait == WAIT_OBJECT_0 + 1) {
            MSG message;
            while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) return;
                TranslateMessage(&message);
                DispatchMessageW(&message);
                if (tactus_backend_stopping(st->host)) return;
            }
            if (st->xinput_get_state) {
                (void)win32_xinput_sync(host, st);
            }
            if (st->winrt_factory) {
                (void)win32_winrt_sync(host, st);
            }
            return;
        }
        if (wait == WAIT_FAILED) return;
        if (wait < WAIT_OBJECT_0 || wait >= WAIT_OBJECT_0 + 1) {
            return;
        }
    }
}

int win32_start(
    const tact_host *host, void **state, char *err, size_t err_cap) {
    LARGE_INTEGER qpc_freq;
    uint32_t qpc_resolution = 0;
    if (QueryPerformanceFrequency(&qpc_freq) && qpc_freq.QuadPart > 0) {
        const uint64_t freq = (uint64_t)qpc_freq.QuadPart;
        qpc_resolution = freq >= 1000000000ull
            ? 1u : (uint32_t)(1000000000ull / freq);
    }
    tactus_backend_set_timestamp_hint(
        host, TACT_TIMESTAMP_RECEIPT, qpc_resolution);
    win32_state *st = (win32_state *)calloc(1, sizeof(*st));
    if (!st) {
        if (err && err_cap) snprintf(err, err_cap, "Win32: out of memory");
        return -1;
    }
    st->host = host;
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
    if (win32_register_standard_devices(host, st) != 0) {
        error = (unsigned long)GetLastError();
        if (error == 0) error = ERROR_NOT_ENOUGH_MEMORY;
        goto fail;
    }
    win32_hid_rescan(host, st);
    win32_xinput_load(st);
    if (st->xinput_get_state) {
        (void)win32_xinput_sync(host, st);
    }
    win32_winrt_load(st);
    if (st->winrt_factory) {
        (void)win32_winrt_sync(host, st);
    }
    *state = st;
    return 0;

fail:
    if (err && err_cap) {
        snprintf(err, err_cap, "Win32 Raw Input start failed (%lu)", error);
    }
    win32_stop(st);
    return -1;
}

const tact_backend_ops tactus_win32_ops = {
    .abi_version = TACT_BACKEND_ABI_VERSION,
    .name = "win32-raw-input",
    .flags = TACT_FEATURE_HOTPLUG | TACT_FEATURE_CONTACTS |
        TACT_FEATURE_TEXT | TACT_FEATURE_OUTPUT |
        TACT_FEATURE_FRAME_GROUPING | TACT_FEATURE_GAMEPAD |
        TACT_FEATURE_ACTIVE_LAYOUT_TEXT | TACT_FEATURE_OUTPUT_LED |
        TACT_FEATURE_OUTPUT_RUMBLE | TACT_FEATURE_OUTPUT_REPORT,
    .start = win32_start,
    .stop = win32_stop,
    .wake = win32_wake,
    .flush = win32_flush,
    .wait = win32_wait,
    .output_scalar = win32_output_scalar,
    .rumble = win32_rumble,
    .output_report = win32_output_report,
};
