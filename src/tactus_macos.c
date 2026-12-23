/* SPDX-License-Identifier: MPL-2.0 */
/*
 * macOS IOHIDManager raw input backend.
 *
 * Runs on the input thread: creates an IOHIDManager matched to mouse, pointer,
 * keyboard, and keypad devices, schedules it on the thread's CFRunLoop, and
 * submits relative pointer motion, buttons, wheel, and keys from IOHID callbacks.
 * A CFRunLoopSource wakes the loop for capture changes and shutdown.
 * Focus/capture gating and synthetic releases belong to the core.
 */
#include "tactus_internal.h"

#include <Availability.h>
#include <Carbon/Carbon.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 101500
#include <IOKit/hid/IOHIDLib.h>
#define TACTUS_MACOS_ACCESS_API 1
#endif

#include <float.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MACOS_HID_PAGE_GENERIC_DESKTOP 0x01u
#define MACOS_HID_PAGE_KEYBOARD 0x07u
#define MACOS_HID_PAGE_BUTTON 0x09u
#define MACOS_HID_PAGE_CONSUMER 0x0Cu

#define MACOS_HID_USAGE_GD_POINTER 0x01u
#define MACOS_HID_USAGE_GD_MOUSE 0x02u
#define MACOS_HID_USAGE_GD_KEYBOARD 0x06u
#define MACOS_HID_USAGE_GD_KEYPAD 0x07u
#define MACOS_HID_USAGE_GD_X 0x30u
#define MACOS_HID_USAGE_GD_Y 0x31u
#define MACOS_HID_USAGE_GD_WHEEL 0x38u
#define MACOS_HID_USAGE_CONSUMER_AC_PAN 0x0238u

typedef struct macos_state {
    tactus *core;
    IOHIDManagerRef manager;
    CFRunLoopRef run_loop;
    CFRunLoopSourceRef wake_source;
    _Atomic int wake_pending;
} macos_state;

static int32_t macos_clamp_i32(int64_t value) {
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int32_t)value;
}

unsigned tactus_macos_hid_button_to_key(unsigned usage) {
    switch (usage) {
        case 1: return TACTUS_KEY_MOUSE_LEFT;
        case 2: return TACTUS_KEY_MOUSE_RIGHT;
        case 3: return TACTUS_KEY_MOUSE_MIDDLE;
        case 4: return TACTUS_KEY_MOUSE_BACK;
        case 5: return TACTUS_KEY_MOUSE_FORWARD;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

static unsigned macos_unicode_to_key(UniChar ch) {
    if (ch >= 'a' && ch <= 'z') {
        return TACTUS_KEY_A + (unsigned)(ch - 'a');
    }
    if (ch >= 'A' && ch <= 'Z') {
        return TACTUS_KEY_A + (unsigned)(ch - 'A');
    }
    if (ch >= '0' && ch <= '9') {
        return TACTUS_KEY_0 + (unsigned)(ch - '0');
    }
    switch (ch) {
        case '-': return TACTUS_KEY_MINUS;
        case '=': return TACTUS_KEY_EQUAL;
        case '[': return TACTUS_KEY_LEFT_BRACKET;
        case ']': return TACTUS_KEY_RIGHT_BRACKET;
        case '\\': return TACTUS_KEY_BACKSLASH;
        case ';': return TACTUS_KEY_SEMICOLON;
        case '\'': return TACTUS_KEY_APOSTROPHE;
        case '`': return TACTUS_KEY_GRAVE;
        case ',': return TACTUS_KEY_COMMA;
        case '.': return TACTUS_KEY_PERIOD;
        case '/': return TACTUS_KEY_SLASH;
        case ' ': return TACTUS_KEY_SPACE;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

/* USB HID keyboard usage -> Apple virtual keycode for the physical position,
 * used to look up the active layout's unshifted symbol with UCKeyTranslate. */
static int macos_hid_usage_to_vk(unsigned usage) {
    switch (usage) {
        case 0x04: return kVK_ANSI_A;
        case 0x05: return kVK_ANSI_B;
        case 0x06: return kVK_ANSI_C;
        case 0x07: return kVK_ANSI_D;
        case 0x08: return kVK_ANSI_E;
        case 0x09: return kVK_ANSI_F;
        case 0x0A: return kVK_ANSI_G;
        case 0x0B: return kVK_ANSI_H;
        case 0x0C: return kVK_ANSI_I;
        case 0x0D: return kVK_ANSI_J;
        case 0x0E: return kVK_ANSI_K;
        case 0x0F: return kVK_ANSI_L;
        case 0x10: return kVK_ANSI_M;
        case 0x11: return kVK_ANSI_N;
        case 0x12: return kVK_ANSI_O;
        case 0x13: return kVK_ANSI_P;
        case 0x14: return kVK_ANSI_Q;
        case 0x15: return kVK_ANSI_R;
        case 0x16: return kVK_ANSI_S;
        case 0x17: return kVK_ANSI_T;
        case 0x18: return kVK_ANSI_U;
        case 0x19: return kVK_ANSI_V;
        case 0x1A: return kVK_ANSI_W;
        case 0x1B: return kVK_ANSI_X;
        case 0x1C: return kVK_ANSI_Y;
        case 0x1D: return kVK_ANSI_Z;
        case 0x1E: return kVK_ANSI_1;
        case 0x1F: return kVK_ANSI_2;
        case 0x20: return kVK_ANSI_3;
        case 0x21: return kVK_ANSI_4;
        case 0x22: return kVK_ANSI_5;
        case 0x23: return kVK_ANSI_6;
        case 0x24: return kVK_ANSI_7;
        case 0x25: return kVK_ANSI_8;
        case 0x26: return kVK_ANSI_9;
        case 0x27: return kVK_ANSI_0;
        case 0x2D: return kVK_ANSI_Minus;
        case 0x2E: return kVK_ANSI_Equal;
        case 0x2F: return kVK_ANSI_LeftBracket;
        case 0x30: return kVK_ANSI_RightBracket;
        case 0x31: return kVK_ANSI_Backslash;
        case 0x32: return kVK_ANSI_Backslash;
        case 0x33: return kVK_ANSI_Semicolon;
        case 0x34: return kVK_ANSI_Quote;
        case 0x35: return kVK_ANSI_Grave;
        case 0x36: return kVK_ANSI_Comma;
        case 0x37: return kVK_ANSI_Period;
        case 0x38: return kVK_ANSI_Slash;
        case 0x64: return kVK_ISO_Section;
        default: return -1;
    }
}

static unsigned macos_us_hid_usage_to_key(unsigned usage) {
    if (usage >= 0x04 && usage <= 0x1D) {
        return TACTUS_KEY_A + (usage - 0x04u);
    }
    switch (usage) {
        case 0x1E: return TACTUS_KEY_1;
        case 0x1F: return TACTUS_KEY_2;
        case 0x20: return TACTUS_KEY_3;
        case 0x21: return TACTUS_KEY_4;
        case 0x22: return TACTUS_KEY_5;
        case 0x23: return TACTUS_KEY_6;
        case 0x24: return TACTUS_KEY_7;
        case 0x25: return TACTUS_KEY_8;
        case 0x26: return TACTUS_KEY_9;
        case 0x27: return TACTUS_KEY_0;
        case 0x2C: return TACTUS_KEY_SPACE;
        case 0x2D: return TACTUS_KEY_MINUS;
        case 0x2E: return TACTUS_KEY_EQUAL;
        case 0x2F: return TACTUS_KEY_LEFT_BRACKET;
        case 0x30: return TACTUS_KEY_RIGHT_BRACKET;
        case 0x31:
        case 0x32:
        case 0x64: return TACTUS_KEY_BACKSLASH;
        case 0x33: return TACTUS_KEY_SEMICOLON;
        case 0x34: return TACTUS_KEY_APOSTROPHE;
        case 0x35: return TACTUS_KEY_GRAVE;
        case 0x36: return TACTUS_KEY_COMMA;
        case 0x37: return TACTUS_KEY_PERIOD;
        case 0x38: return TACTUS_KEY_SLASH;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

static unsigned macos_translate_usage_with_layout(unsigned usage) {
    const int vk = macos_hid_usage_to_vk(usage);
    if (vk < 0) return macos_us_hid_usage_to_key(usage);

    TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
    if (!source) return macos_us_hid_usage_to_key(usage);
    CFDataRef data = (CFDataRef)TISGetInputSourceProperty(
        source, kTISPropertyUnicodeKeyLayoutData);
    if (!data) {
        CFRelease(source);
        return macos_us_hid_usage_to_key(usage);
    }

    const UCKeyboardLayout *layout =
        (const UCKeyboardLayout *)CFDataGetBytePtr(data);
    UInt32 dead_key_state = 0;
    UniChar chars[4];
    UniCharCount length = 0;
    const OSStatus status = UCKeyTranslate(
        layout, (UInt16)vk, kUCKeyActionDown, 0, (UInt32)LMGetKbdType(),
        kUCKeyTranslateNoDeadKeysMask, &dead_key_state,
        (UniCharCount)(sizeof(chars) / sizeof(chars[0])), &length, chars);
    CFRelease(source);

    if (status != noErr || length == 0) {
        return macos_us_hid_usage_to_key(usage);
    }
    return macos_unicode_to_key(chars[0]);
}

unsigned tactus_macos_hid_usage_to_key(unsigned usage) {
    switch (usage) {
        case 0x28: return TACTUS_KEY_ENTER;
        case 0x29: return TACTUS_KEY_ESCAPE;
        case 0x2A: return TACTUS_KEY_BACKSPACE;
        case 0x2B: return TACTUS_KEY_TAB;
        case 0x2C: return TACTUS_KEY_SPACE;
        case 0x39: return TACTUS_KEY_CAPS_LOCK;

        case 0x3A: case 0x3B: case 0x3C: case 0x3D:
        case 0x3E: case 0x3F: case 0x40: case 0x41:
        case 0x42: case 0x43: case 0x44: case 0x45:
            return TACTUS_KEY_F1 + (usage - 0x3Au);

        case 0x46: return TACTUS_KEY_PRINT_SCREEN;
        case 0x47: return TACTUS_KEY_SCROLL_LOCK;
        case 0x48: return TACTUS_KEY_PAUSE;
        case 0x49: return TACTUS_KEY_INSERT;
        case 0x4A: return TACTUS_KEY_HOME;
        case 0x4B: return TACTUS_KEY_PAGE_UP;
        case 0x4C: return TACTUS_KEY_DELETE;
        case 0x4D: return TACTUS_KEY_END;
        case 0x4E: return TACTUS_KEY_PAGE_DOWN;
        case 0x4F: return TACTUS_KEY_RIGHT;
        case 0x50: return TACTUS_KEY_LEFT;
        case 0x51: return TACTUS_KEY_DOWN;
        case 0x52: return TACTUS_KEY_UP;
        case 0x53: return TACTUS_KEY_NUM_LOCK;

        case 0x54: return TACTUS_KEY_KP_DIVIDE;
        case 0x55: return TACTUS_KEY_KP_MULTIPLY;
        case 0x56: return TACTUS_KEY_KP_SUBTRACT;
        case 0x57: return TACTUS_KEY_KP_ADD;
        case 0x58: return TACTUS_KEY_KP_ENTER;
        case 0x59: return TACTUS_KEY_KP_1;
        case 0x5A: return TACTUS_KEY_KP_2;
        case 0x5B: return TACTUS_KEY_KP_3;
        case 0x5C: return TACTUS_KEY_KP_4;
        case 0x5D: return TACTUS_KEY_KP_5;
        case 0x5E: return TACTUS_KEY_KP_6;
        case 0x5F: return TACTUS_KEY_KP_7;
        case 0x60: return TACTUS_KEY_KP_8;
        case 0x61: return TACTUS_KEY_KP_9;
        case 0x62: return TACTUS_KEY_KP_0;
        case 0x63: return TACTUS_KEY_KP_DECIMAL;
        case 0x65: return TACTUS_KEY_MENU;

        case 0xE0: return TACTUS_KEY_LEFT_CONTROL;
        case 0xE1: return TACTUS_KEY_LEFT_SHIFT;
        case 0xE2: return TACTUS_KEY_LEFT_ALT;
        case 0xE3: return TACTUS_KEY_LEFT_SUPER;
        case 0xE4: return TACTUS_KEY_RIGHT_CONTROL;
        case 0xE5: return TACTUS_KEY_RIGHT_SHIFT;
        case 0xE6: return TACTUS_KEY_RIGHT_ALT;
        case 0xE7: return TACTUS_KEY_RIGHT_SUPER;

        case 0x04: case 0x05: case 0x06: case 0x07:
        case 0x08: case 0x09: case 0x0A: case 0x0B:
        case 0x0C: case 0x0D: case 0x0E: case 0x0F:
        case 0x10: case 0x11: case 0x12: case 0x13:
        case 0x14: case 0x15: case 0x16: case 0x17:
        case 0x18: case 0x19: case 0x1A: case 0x1B:
        case 0x1C: case 0x1D: case 0x1E: case 0x1F:
        case 0x20: case 0x21: case 0x22: case 0x23:
        case 0x24: case 0x25: case 0x26: case 0x27:
        case 0x2D: case 0x2E: case 0x2F: case 0x30:
        case 0x31: case 0x32: case 0x33: case 0x34:
        case 0x35: case 0x36: case 0x37: case 0x38:
        case 0x64:
            return macos_translate_usage_with_layout(usage);

        default:
            return TACTUS_KEY_UNKNOWN;
    }
}

static void macos_input_value_callback(
    void *context, IOReturn result, void *sender, IOHIDValueRef value) {
    (void)result;
    (void)sender;
    macos_state *st = (macos_state *)context;
    if (!st || !st->core || !value) return;

    IOHIDElementRef element = IOHIDValueGetElement(value);
    if (!element) return;
    const uint32_t page = IOHIDElementGetUsagePage(element);
    const uint32_t usage = IOHIDElementGetUsage(element);
    const CFIndex integer = IOHIDValueGetIntegerValue(value);
    const uint64_t timestamp = tactus_now_ns();

    if (page == MACOS_HID_PAGE_GENERIC_DESKTOP) {
        if (usage == MACOS_HID_USAGE_GD_X) {
            if (!IOHIDElementIsRelative(element)) return;
            const int32_t dx = macos_clamp_i32((int64_t)integer);
            if (dx != 0) {
                tactus_internal_submit(
                    st->core, timestamp, TACTUS_EVENT_MOUSE_MOTION, 0, dx, 0);
            }
        } else if (usage == MACOS_HID_USAGE_GD_Y) {
            if (!IOHIDElementIsRelative(element)) return;
            const int32_t dy = macos_clamp_i32((int64_t)integer);
            if (dy != 0) {
                tactus_internal_submit(
                    st->core, timestamp, TACTUS_EVENT_MOUSE_MOTION, 0, 0, dy);
            }
        } else if (usage == MACOS_HID_USAGE_GD_WHEEL) {
            const int32_t delta =
                macos_clamp_i32((int64_t)integer * 120);
            if (delta != 0) {
                tactus_internal_submit(
                    st->core, timestamp, TACTUS_EVENT_WHEEL, 0, delta, 0);
            }
        }
    } else if (page == MACOS_HID_PAGE_CONSUMER &&
               usage == MACOS_HID_USAGE_CONSUMER_AC_PAN) {
        const int32_t delta = macos_clamp_i32((int64_t)integer * 120);
        if (delta != 0) {
            tactus_internal_submit(
                st->core, timestamp, TACTUS_EVENT_WHEEL, 0, 0, delta);
        }
    } else if (page == MACOS_HID_PAGE_BUTTON) {
        const unsigned code = tactus_macos_hid_button_to_key(usage);
        tactus_internal_submit(
            st->core, timestamp, TACTUS_EVENT_MOUSE_BUTTON, code,
            integer != 0 ? 1 : 0, 0);
    } else if (page == MACOS_HID_PAGE_KEYBOARD) {
        if (usage < 0x04) return; /* error/rollover usages */
        const unsigned code = tactus_macos_hid_usage_to_key(usage);
        tactus_internal_submit(
            st->core, timestamp, TACTUS_EVENT_KEY, code,
            integer != 0 ? 1 : 0, 0);
    }
}

static void macos_wake_perform(void *info) {
    macos_state *st = (macos_state *)info;
    if (!st) return;
    atomic_store_explicit(&st->wake_pending, 1, memory_order_release);
    if (st->run_loop) CFRunLoopStop(st->run_loop);
}

static CFDictionaryRef macos_matching_dictionary(
    uint32_t usage_page, uint32_t usage) {
    CFMutableDictionaryRef dict = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!dict) return NULL;
    CFNumberRef page_ref = CFNumberCreate(
        kCFAllocatorDefault, kCFNumberIntType, &usage_page);
    CFNumberRef usage_ref = CFNumberCreate(
        kCFAllocatorDefault, kCFNumberIntType, &usage);
    if (!page_ref || !usage_ref) {
        if (page_ref) CFRelease(page_ref);
        if (usage_ref) CFRelease(usage_ref);
        CFRelease(dict);
        return NULL;
    }
    CFDictionarySetValue(
        dict, CFSTR(kIOHIDDeviceUsagePageKey), page_ref);
    CFDictionarySetValue(
        dict, CFSTR(kIOHIDDeviceUsageKey), usage_ref);
    CFRelease(page_ref);
    CFRelease(usage_ref);
    return dict;
}

static int macos_start(tactus *core, char *err, size_t err_cap) {
#if defined(TACTUS_MACOS_ACCESS_API)
    IOHIDAccessType access = IOHIDCheckAccess(kIOHIDRequestTypeListenEvent);
    if (access == kIOHIDAccessTypeUnknown) {
        (void)IOHIDRequestAccess(kIOHIDRequestTypeListenEvent);
        access = IOHIDCheckAccess(kIOHIDRequestTypeListenEvent);
    }
    if (access != kIOHIDAccessTypeGranted) {
        snprintf(
            err, err_cap,
            "macOS: Input Monitoring permission is required for raw input");
        return -1;
    }
#endif

    macos_state *st = (macos_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "macOS: state allocation failed");
        return -1;
    }
    st->core = core;
    atomic_init(&st->wake_pending, 0);
    st->run_loop = CFRunLoopGetCurrent();
    CFRetain(st->run_loop);

    st->manager = IOHIDManagerCreate(
        kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!st->manager) {
        snprintf(err, err_cap, "macOS: IOHIDManagerCreate failed");
        goto fail;
    }

    CFMutableArrayRef matches = CFArrayCreateMutable(
        kCFAllocatorDefault, 4, &kCFTypeArrayCallBacks);
    if (!matches) {
        snprintf(err, err_cap, "macOS: matching array allocation failed");
        goto fail;
    }
    static const uint32_t usages[][2] = {
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_MOUSE },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_POINTER },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_KEYBOARD },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_KEYPAD },
    };
    for (size_t i = 0; i < sizeof(usages) / sizeof(usages[0]); ++i) {
        CFDictionaryRef dict =
            macos_matching_dictionary(usages[i][0], usages[i][1]);
        if (!dict) continue;
        CFArrayAppendValue(matches, dict);
        CFRelease(dict);
    }
    IOHIDManagerSetDeviceMatchingMultiple(st->manager, matches);
    CFRelease(matches);

    CFRunLoopSourceContext source_context;
    memset(&source_context, 0, sizeof(source_context));
    source_context.info = st;
    source_context.perform = macos_wake_perform;
    st->wake_source = CFRunLoopSourceCreate(
        kCFAllocatorDefault, 0, &source_context);
    if (!st->wake_source) {
        snprintf(err, err_cap, "macOS: wake source allocation failed");
        goto fail;
    }
    CFRunLoopAddSource(
        st->run_loop, st->wake_source, kCFRunLoopDefaultMode);

    IOHIDManagerRegisterInputValueCallback(
        st->manager, macos_input_value_callback, st);
    IOHIDManagerScheduleWithRunLoop(
        st->manager, st->run_loop, kCFRunLoopDefaultMode);

    const IOReturn open_result =
        IOHIDManagerOpen(st->manager, kIOHIDOptionsTypeNone);
    if (open_result != kIOReturnSuccess) {
        snprintf(
            err, err_cap,
            "macOS: IOHIDManagerOpen failed (0x%x); check Input Monitoring "
            "permission",
            (unsigned)open_result);
        goto fail;
    }

    core->backend = st;
    return 0;

fail:
    if (st->manager) {
        IOHIDManagerUnscheduleFromRunLoop(
            st->manager, st->run_loop, kCFRunLoopDefaultMode);
        IOHIDManagerClose(st->manager, kIOHIDOptionsTypeNone);
        CFRelease(st->manager);
    }
    if (st->wake_source) {
        CFRunLoopRemoveSource(
            st->run_loop, st->wake_source, kCFRunLoopDefaultMode);
        CFRelease(st->wake_source);
    }
    if (st->run_loop) CFRelease(st->run_loop);
    free(st);
    return -1;
}

static void macos_stop(tactus *core) {
    macos_state *st = (macos_state *)core->backend;
    if (!st) return;
    if (st->manager) {
        IOHIDManagerUnscheduleFromRunLoop(
            st->manager, st->run_loop, kCFRunLoopDefaultMode);
        IOHIDManagerClose(st->manager, kIOHIDOptionsTypeNone);
        CFRelease(st->manager);
        st->manager = NULL;
    }
    if (st->wake_source) {
        CFRunLoopRemoveSource(
            st->run_loop, st->wake_source, kCFRunLoopDefaultMode);
        CFRelease(st->wake_source);
        st->wake_source = NULL;
    }
    if (st->run_loop) {
        CFRelease(st->run_loop);
        st->run_loop = NULL;
    }
    free(st);
    core->backend = NULL;
}

static void macos_wake(tactus *core) {
    macos_state *st = (macos_state *)core->backend;
    if (!st || !st->wake_source || !st->run_loop) return;
    CFRunLoopSourceSignal(st->wake_source);
    CFRunLoopWakeUp(st->run_loop);
}

static void macos_flush(tactus *core) {
    macos_state *st = (macos_state *)core->backend;
    if (!st) return;
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, false);
}

static void macos_wait(tactus *core) {
    macos_state *st = (macos_state *)core->backend;
    if (!st || !st->run_loop) return;

    for (;;) {
        if (tactus_internal_stopping(core)) return;
        if (atomic_exchange_explicit(
                &st->wake_pending, 0, memory_order_acq_rel) != 0) {
            return;
        }
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, DBL_MAX, false);
    }
}

const tactus_backend_ops tactus_macos_ops = {
    .name = "macos-iohid",
    .flags = TACTUS_CAP_MOUSE | TACTUS_CAP_KEYBOARD |
             TACTUS_CAP_WHEEL | TACTUS_CAP_RAW_MOTION,
    .start = macos_start,
    .stop = macos_stop,
    .wake = macos_wake,
    .flush = macos_flush,
    .wait = macos_wait,
};
