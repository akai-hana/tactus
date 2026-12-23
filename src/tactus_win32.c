/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Windows Raw Input backend.
 *
 * Runs on the input thread: creates a message-only window, registers raw
 * mouse/keyboard devices with RIDEV_INPUTSINK, and waits on a wake event plus
 * the thread message queue. Reports are timestamped on receipt; capture gating
 * and synthetic releases belong to the core.
 */
#define WIN32_LEAN_AND_MEAN
#include "tactus_internal.h"

#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct win32_state {
    HWND hwnd;
    HANDLE wake_event;
    HINSTANCE instance;
    ATOM class_atom;
} win32_state;

typedef struct win32_button_event {
    USHORT mask;
    unsigned key;
    int press;
} win32_button_event;

static const wchar_t win32_class_name[] = L"TactusRawInputWindow";

static const win32_button_event win32_button_events[] = {
    { RI_MOUSE_LEFT_BUTTON_DOWN, TACTUS_KEY_MOUSE_LEFT, 1 },
    { RI_MOUSE_LEFT_BUTTON_UP, TACTUS_KEY_MOUSE_LEFT, 0 },
    { RI_MOUSE_RIGHT_BUTTON_DOWN, TACTUS_KEY_MOUSE_RIGHT, 1 },
    { RI_MOUSE_RIGHT_BUTTON_UP, TACTUS_KEY_MOUSE_RIGHT, 0 },
    { RI_MOUSE_MIDDLE_BUTTON_DOWN, TACTUS_KEY_MOUSE_MIDDLE, 1 },
    { RI_MOUSE_MIDDLE_BUTTON_UP, TACTUS_KEY_MOUSE_MIDDLE, 0 },
    { RI_MOUSE_BUTTON_4_DOWN, TACTUS_KEY_MOUSE_BACK, 1 },
    { RI_MOUSE_BUTTON_4_UP, TACTUS_KEY_MOUSE_BACK, 0 },
    { RI_MOUSE_BUTTON_5_DOWN, TACTUS_KEY_MOUSE_FORWARD, 1 },
    { RI_MOUSE_BUTTON_5_UP, TACTUS_KEY_MOUSE_FORWARD, 0 },
};

unsigned tactus_win32_mouse_button_to_key(unsigned flag) {
    switch (flag) {
        case RI_MOUSE_LEFT_BUTTON_DOWN:
        case RI_MOUSE_LEFT_BUTTON_UP:
            return TACTUS_KEY_MOUSE_LEFT;
        case RI_MOUSE_RIGHT_BUTTON_DOWN:
        case RI_MOUSE_RIGHT_BUTTON_UP:
            return TACTUS_KEY_MOUSE_RIGHT;
        case RI_MOUSE_MIDDLE_BUTTON_DOWN:
        case RI_MOUSE_MIDDLE_BUTTON_UP:
            return TACTUS_KEY_MOUSE_MIDDLE;
        case RI_MOUSE_BUTTON_4_DOWN:
        case RI_MOUSE_BUTTON_4_UP:
            return TACTUS_KEY_MOUSE_BACK;
        case RI_MOUSE_BUTTON_5_DOWN:
        case RI_MOUSE_BUTTON_5_UP:
            return TACTUS_KEY_MOUSE_FORWARD;
        default:
            return TACTUS_KEY_UNKNOWN;
    }
}

unsigned tactus_win32_vkey_to_key(unsigned vkey) {
    if (vkey >= 'A' && vkey <= 'Z') return TACTUS_KEY_A + (vkey - 'A');
    if (vkey >= '0' && vkey <= '9') return TACTUS_KEY_0 + (vkey - '0');
    if (vkey >= VK_F1 && vkey <= VK_F12) return TACTUS_KEY_F1 + (vkey - VK_F1);

    switch (vkey) {
        case VK_ESCAPE: return TACTUS_KEY_ESCAPE;
        case VK_TAB: return TACTUS_KEY_TAB;
        case VK_CAPITAL: return TACTUS_KEY_CAPS_LOCK;
        case VK_BACK: return TACTUS_KEY_BACKSPACE;
        case VK_RETURN: return TACTUS_KEY_ENTER;
        case VK_SPACE: return TACTUS_KEY_SPACE;

        case VK_LSHIFT: case VK_SHIFT: return TACTUS_KEY_LEFT_SHIFT;
        case VK_RSHIFT: return TACTUS_KEY_RIGHT_SHIFT;
        case VK_LCONTROL: case VK_CONTROL: return TACTUS_KEY_LEFT_CONTROL;
        case VK_RCONTROL: return TACTUS_KEY_RIGHT_CONTROL;
        case VK_LMENU: case VK_MENU: return TACTUS_KEY_LEFT_ALT;
        case VK_RMENU: return TACTUS_KEY_RIGHT_ALT;
        case VK_LWIN: return TACTUS_KEY_LEFT_SUPER;
        case VK_RWIN: return TACTUS_KEY_RIGHT_SUPER;

        case VK_OEM_MINUS: return TACTUS_KEY_MINUS;
        case VK_OEM_PLUS: return TACTUS_KEY_EQUAL;
        case VK_OEM_4: return TACTUS_KEY_LEFT_BRACKET;
        case VK_OEM_6: return TACTUS_KEY_RIGHT_BRACKET;
        case VK_OEM_5: return TACTUS_KEY_BACKSLASH;
        case VK_OEM_1: return TACTUS_KEY_SEMICOLON;
        case VK_OEM_7: return TACTUS_KEY_APOSTROPHE;
        case VK_OEM_3: return TACTUS_KEY_GRAVE;
        case VK_OEM_COMMA: return TACTUS_KEY_COMMA;
        case VK_OEM_PERIOD: return TACTUS_KEY_PERIOD;
        case VK_OEM_2: return TACTUS_KEY_SLASH;

        case VK_INSERT: return TACTUS_KEY_INSERT;
        case VK_DELETE: return TACTUS_KEY_DELETE;
        case VK_HOME: return TACTUS_KEY_HOME;
        case VK_END: return TACTUS_KEY_END;
        case VK_PRIOR: return TACTUS_KEY_PAGE_UP;
        case VK_NEXT: return TACTUS_KEY_PAGE_DOWN;
        case VK_UP: return TACTUS_KEY_UP;
        case VK_DOWN: return TACTUS_KEY_DOWN;
        case VK_LEFT: return TACTUS_KEY_LEFT;
        case VK_RIGHT: return TACTUS_KEY_RIGHT;

        case VK_NUMPAD0: return TACTUS_KEY_KP_0;
        case VK_NUMPAD1: return TACTUS_KEY_KP_1;
        case VK_NUMPAD2: return TACTUS_KEY_KP_2;
        case VK_NUMPAD3: return TACTUS_KEY_KP_3;
        case VK_NUMPAD4: return TACTUS_KEY_KP_4;
        case VK_NUMPAD5: return TACTUS_KEY_KP_5;
        case VK_NUMPAD6: return TACTUS_KEY_KP_6;
        case VK_NUMPAD7: return TACTUS_KEY_KP_7;
        case VK_NUMPAD8: return TACTUS_KEY_KP_8;
        case VK_NUMPAD9: return TACTUS_KEY_KP_9;
        case VK_DECIMAL: return TACTUS_KEY_KP_DECIMAL;
        case VK_DIVIDE: return TACTUS_KEY_KP_DIVIDE;
        case VK_MULTIPLY: return TACTUS_KEY_KP_MULTIPLY;
        case VK_SUBTRACT: return TACTUS_KEY_KP_SUBTRACT;
        case VK_ADD: return TACTUS_KEY_KP_ADD;
        case VK_NUMLOCK: return TACTUS_KEY_NUM_LOCK;

        case VK_SNAPSHOT: return TACTUS_KEY_PRINT_SCREEN;
        case VK_SCROLL: return TACTUS_KEY_SCROLL_LOCK;
        case VK_PAUSE: return TACTUS_KEY_PAUSE;
        case VK_APPS: return TACTUS_KEY_MENU;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

unsigned tactus_win32_raw_key_code(
    unsigned vkey, unsigned make_code, unsigned flags) {
    const int extended = (flags & RI_KEY_E0) != 0;

    /* Numpad Enter is the extended form of VK_RETURN. */
    if (vkey == VK_RETURN) {
        return extended ? TACTUS_KEY_KP_ENTER : TACTUS_KEY_ENTER;
    }

    /* Numpad keys share scan codes with navigation keys when Num Lock is off;
     * navigation keys carry the E0 prefix and fall through to VKey mapping. */
    if (!extended) {
        switch (make_code) {
            case 0x52: return TACTUS_KEY_KP_0;
            case 0x4F: return TACTUS_KEY_KP_1;
            case 0x50: return TACTUS_KEY_KP_2;
            case 0x51: return TACTUS_KEY_KP_3;
            case 0x4B: return TACTUS_KEY_KP_4;
            case 0x4C: return TACTUS_KEY_KP_5;
            case 0x4D: return TACTUS_KEY_KP_6;
            case 0x47: return TACTUS_KEY_KP_7;
            case 0x48: return TACTUS_KEY_KP_8;
            case 0x49: return TACTUS_KEY_KP_9;
            case 0x53: return TACTUS_KEY_KP_DECIMAL;
            case 0x37: return TACTUS_KEY_KP_MULTIPLY;
            case 0x4A: return TACTUS_KEY_KP_SUBTRACT;
            case 0x4E: return TACTUS_KEY_KP_ADD;
            default: break;
        }
    } else if (make_code == 0x35) {
        return TACTUS_KEY_KP_DIVIDE;
    }

    switch (vkey) {
        case VK_SHIFT:
            return make_code == 0x36 ? TACTUS_KEY_RIGHT_SHIFT : TACTUS_KEY_LEFT_SHIFT;
        case VK_CONTROL:
            return extended ? TACTUS_KEY_RIGHT_CONTROL : TACTUS_KEY_LEFT_CONTROL;
        case VK_MENU:
            return extended ? TACTUS_KEY_RIGHT_ALT : TACTUS_KEY_LEFT_ALT;
        default:
            return tactus_win32_vkey_to_key(vkey);
    }
}

static void handle_raw_input(tactus *core, HRAWINPUT raw_handle) {
    RAWINPUT raw;
    UINT size = (UINT)sizeof(raw);
    const UINT got = GetRawInputData(
        raw_handle, RID_INPUT, &raw, &size, (UINT)sizeof(RAWINPUTHEADER));
    if (got == (UINT)-1 || got != size) return;

    if (raw.header.dwType == RIM_TYPEMOUSE) {
        const RAWMOUSE *mouse = &raw.data.mouse;
        const uint64_t timestamp = tactus_now_ns();

        if ((mouse->usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
            const int32_t dx = (int32_t)mouse->lLastX;
            const int32_t dy = (int32_t)mouse->lLastY;
            if (dx != 0 || dy != 0) {
                tactus_internal_submit(
                    core, timestamp, TACTUS_EVENT_MOUSE_MOTION, 0, dx, dy);
            }
        }

        const USHORT flags = mouse->usButtonFlags;
        if (flags != 0) {
            for (size_t i = 0;
                 i < sizeof(win32_button_events) / sizeof(win32_button_events[0]);
                 ++i) {
                const win32_button_event *be = &win32_button_events[i];
                if ((flags & be->mask) != 0) {
                    tactus_internal_submit(
                        core, timestamp, TACTUS_EVENT_MOUSE_BUTTON,
                        be->key, be->press, 0);
                }
            }

            if (flags & RI_MOUSE_WHEEL) {
                const int32_t delta = (int32_t)(int16_t)mouse->usButtonData;
                if (delta != 0) {
                    tactus_internal_submit(
                        core, timestamp, TACTUS_EVENT_WHEEL, 0, delta, 0);
                }
            }
            if (flags & RI_MOUSE_HWHEEL) {
                const int32_t delta = (int32_t)(int16_t)mouse->usButtonData;
                if (delta != 0) {
                    tactus_internal_submit(
                        core, timestamp, TACTUS_EVENT_WHEEL, 0, 0, delta);
                }
            }
        }
    } else if (raw.header.dwType == RIM_TYPEKEYBOARD) {
        const RAWKEYBOARD *kb = &raw.data.keyboard;
        if (kb->VKey == 0 || kb->VKey == 0xFF) return;
        const uint64_t timestamp = tactus_now_ns();
        const unsigned code = tactus_win32_raw_key_code(
            kb->VKey, kb->MakeCode, kb->Flags);
        const int press = (kb->Flags & RI_KEY_BREAK) == 0;
        tactus_internal_submit(
            core, timestamp, TACTUS_EVENT_KEY, code, press ? 1 : 0, 0);
    }
}

static LRESULT CALLBACK win32_window_proc(
    HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int win32_start(tactus *core, char *err, size_t err_cap) {
    win32_state *st = (win32_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "Win32: state allocation failed");
        return -1;
    }

    WNDCLASSEXW wc;
    RAWINPUTDEVICE devices[2];

    st->wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!st->wake_event) {
        snprintf(err, err_cap, "Win32: CreateEvent failed (%lu)",
                 (unsigned long)GetLastError());
        goto fail;
    }

    st->instance = GetModuleHandleW(NULL);
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = win32_window_proc;
    wc.hInstance = st->instance;
    wc.lpszClassName = win32_class_name;
    st->class_atom = RegisterClassExW(&wc);
    if (!st->class_atom && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        snprintf(err, err_cap, "Win32: RegisterClass failed (%lu)",
                 (unsigned long)GetLastError());
        goto fail;
    }

    st->hwnd = CreateWindowExW(
        0, win32_class_name, L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, NULL, st->instance, NULL);
    if (!st->hwnd) {
        snprintf(err, err_cap, "Win32: CreateWindow failed (%lu)",
                 (unsigned long)GetLastError());
        goto fail;
    }

    devices[0].usUsagePage = 0x01; /* generic desktop controls */
    devices[0].usUsage = 0x02;     /* mouse */
    devices[0].dwFlags = RIDEV_INPUTSINK;
    devices[0].hwndTarget = st->hwnd;
    devices[1].usUsagePage = 0x01;
    devices[1].usUsage = 0x06;     /* keyboard */
    devices[1].dwFlags = RIDEV_INPUTSINK;
    devices[1].hwndTarget = st->hwnd;
    if (!RegisterRawInputDevices(devices, 2, (UINT)sizeof(RAWINPUTDEVICE))) {
        snprintf(err, err_cap, "Win32: RegisterRawInputDevices failed (%lu)",
                 (unsigned long)GetLastError());
        goto fail;
    }

    core->backend = st;
    return 0;

fail:
    if (st->hwnd) DestroyWindow(st->hwnd);
    if (st->class_atom) UnregisterClassW(win32_class_name, st->instance);
    if (st->wake_event) CloseHandle(st->wake_event);
    free(st);
    return -1;
}

static void win32_stop(tactus *core) {
    win32_state *st = (win32_state *)core->backend;
    if (!st) return;

    RAWINPUTDEVICE devices[2];
    memset(devices, 0, sizeof(devices));
    devices[0].usUsagePage = 0x01;
    devices[0].usUsage = 0x02;
    devices[0].dwFlags = RIDEV_REMOVE;
    devices[0].hwndTarget = NULL;
    devices[1].usUsagePage = 0x01;
    devices[1].usUsage = 0x06;
    devices[1].dwFlags = RIDEV_REMOVE;
    devices[1].hwndTarget = NULL;
    RegisterRawInputDevices(devices, 2, (UINT)sizeof(RAWINPUTDEVICE));

    if (st->hwnd) DestroyWindow(st->hwnd);
    if (st->class_atom) UnregisterClassW(win32_class_name, st->instance);
    if (st->wake_event) CloseHandle(st->wake_event);
    free(st);
    core->backend = NULL;
}

static void win32_wake(tactus *core) {
    win32_state *st = (win32_state *)core->backend;
    if (st && st->wake_event) SetEvent(st->wake_event);
}

static void win32_flush(tactus *core) {
    win32_state *st = (win32_state *)core->backend;
    if (!st) return;
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message != WM_INPUT) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

static void win32_wait(tactus *core) {
    win32_state *st = (win32_state *)core->backend;
    if (!st || !st->wake_event) return;

    for (;;) {
        if (tactus_internal_stopping(core)) return;
        HANDLE wake = st->wake_event;
        const DWORD result = MsgWaitForMultipleObjects(
            1, &wake, FALSE, INFINITE, QS_ALLINPUT);
        if (result == WAIT_OBJECT_0) {
            return; /* wake event (auto-reset) */
        }
        if (result == WAIT_OBJECT_0 + 1) {
            MSG msg;
            for (;;) {
                if (tactus_internal_stopping(core) ||
                    WaitForSingleObject(wake, 0) == WAIT_OBJECT_0) {
                    return; /* let the core sync capture/stop before more input */
                }
                if (!PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) break;
                if (msg.message == WM_INPUT) {
                    handle_raw_input(core, (HRAWINPUT)msg.lParam);
                } else {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            return;
        }
        if (result == WAIT_FAILED) return;
    }
}

const tactus_backend_ops tactus_win32_ops = {
    .name = "win32-rawinput",
    .flags = TACTUS_CAP_MOUSE | TACTUS_CAP_KEYBOARD | TACTUS_CAP_WHEEL | TACTUS_CAP_RAW_MOTION,
    .start = win32_start,
    .stop = win32_stop,
    .wake = win32_wake,
    .flush = win32_flush,
    .wait = win32_wait,
};
