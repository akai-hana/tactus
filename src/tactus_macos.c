/* SPDX-License-Identifier: MPL-2.0 */
/*
 * macOS IOHIDManager raw input backend.
 *
 * Runs on the input thread: creates an IOHIDManager matched to Generic Desktop
 * pointer/mouse/joystick/gamepad/keyboard/keypad/multiaxis/system-control,
 * Consumer Control, and digitizer collections (generic/pen/touch screen/touch
 * pad), schedules it on the thread's CFRunLoop, enumerates input elements, and
 * submits generic control/axis frames from IOHID value callbacks. Device
 * matching/removal callbacks maintain hotplug state.
 *
 * Digitizer collections with a tip/range signal are also translated into
 * multi-contact events with normalized coordinates, pressure, and tilt.
 * Keyboard controls still expose physical HID usages; in addition, presses are
 * translated through the active keyboard layout with UCKeyTranslate (including
 * dead-key composition and surrogate pairs) into text events. Output and
 * feature HID elements are exposed as writable outputs (LED values and raw
 * reports). GameController framework controllers are exposed through a
 * dynamic Objective-C runtime adapter as ordinary gamepad devices. There is no
 * native gesture protocol, so no gestures are synthesized. A CFRunLoopSource
 * wakes the loop for capture changes and shutdown. Focus/capture gating and
 * synthetic neutralization belong to the core.
 */
#include "tactus_internal.h"

#include <Availability.h>
#include <Carbon/Carbon.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDElement.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <IOKit/hid/IOHIDValue.h>
#include <mach/mach_time.h>
#include <objc/message.h>
#include <objc/runtime.h>
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 101500
#include <IOKit/hidsystem/IOHIDLib.h>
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
#define MACOS_HID_PAGE_DIGITIZER 0x0Du

#define MACOS_HID_USAGE_GD_POINTER 0x01u
#define MACOS_HID_USAGE_GD_MOUSE 0x02u
#define MACOS_HID_USAGE_GD_JOYSTICK 0x04u
#define MACOS_HID_USAGE_GD_GAMEPAD 0x05u
#define MACOS_HID_USAGE_GD_KEYBOARD 0x06u
#define MACOS_HID_USAGE_GD_KEYPAD 0x07u
#define MACOS_HID_USAGE_GD_MULTIAXIS 0x08u
#define MACOS_HID_USAGE_GD_SYSTEM_CONTROL 0x80u
#define MACOS_HID_USAGE_GD_X 0x30u
#define MACOS_HID_USAGE_GD_Y 0x31u
#define MACOS_HID_USAGE_GD_Z 0x32u
#define MACOS_HID_USAGE_GD_RX 0x33u
#define MACOS_HID_USAGE_GD_RY 0x34u
#define MACOS_HID_USAGE_GD_RZ 0x35u
#define MACOS_HID_USAGE_GD_SLIDER 0x36u
#define MACOS_HID_USAGE_GD_DIAL 0x37u
#define MACOS_HID_USAGE_GD_WHEEL 0x38u
#define MACOS_HID_USAGE_GD_HAT_SWITCH 0x39u
#define MACOS_HID_USAGE_CONSUMER_CONTROL 0x01u
#define MACOS_HID_USAGE_CONSUMER_AC_PAN 0x0238u
#define MACOS_HID_USAGE_DIGITIZER 0x01u
#define MACOS_HID_USAGE_DIGITIZER_PEN 0x02u
#define MACOS_HID_USAGE_DIGITIZER_TOUCH_SCREEN 0x04u
#define MACOS_HID_USAGE_DIGITIZER_TOUCH_PAD 0x05u
#define MACOS_HID_USAGE_DIGITIZER_STYLUS 0x20u
#define MACOS_HID_USAGE_DIGITIZER_PUCK 0x21u
#define MACOS_HID_USAGE_DIGITIZER_FINGER 0x22u
#define MACOS_HID_USAGE_DIGITIZER_TIP_SWITCH 0x42u
#define MACOS_HID_USAGE_DIGITIZER_ERASER 0x45u
#define MACOS_HID_USAGE_DIGITIZER_IN_RANGE 0x32u
#define MACOS_HID_USAGE_DIGITIZER_CONTACT_ID 0x51u
#define MACOS_HID_USAGE_DIGITIZER_PRESSURE 0x30u
#define MACOS_HID_USAGE_DIGITIZER_TILT_X 0x3Du
#define MACOS_HID_USAGE_DIGITIZER_TILT_Y 0x3Eu
#define MACOS_HID_PAGE_LED 0x08u
#define MACOS_MAX_CONTACTS 64u
#define MACOS_GAMECONTROLLER_POLL_INTERVAL 0.008

enum {
    MACOS_NATIVE_HID = 1,
    MACOS_NATIVE_HID_OUTPUT_LED = 2,
    MACOS_NATIVE_HID_FEATURE_LED = 3,
    MACOS_NATIVE_HID_OUTPUT_REPORT = 4,
    MACOS_NATIVE_HID_FEATURE_REPORT = 5,
    MACOS_NATIVE_GAMECONTROLLER = 6
};

enum {
    MACOS_PTR_X = 1,
    MACOS_PTR_Y = 2,
    MACOS_PTR_WHEEL_X = 3,
    MACOS_PTR_WHEEL_Y = 4,
    MACOS_PTR_BUTTON_LEFT = 5,
    MACOS_PTR_BUTTON_RIGHT = 6,
    MACOS_PTR_BUTTON_MIDDLE = 7,
    MACOS_PTR_BUTTON_BACK = 8,
    MACOS_PTR_BUTTON_FORWARD = 9
};

typedef struct macos_control_map {
    uint32_t id;
    IOHIDElementRef element;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t native_code;
    tactus_control_kind kind;
    tactus_control_role role;
    int32_t logical_min;
    int32_t logical_max;
    int32_t target_min;
    int32_t target_max;
    int scale_120;
    int has_last;
    int32_t last_value;
} macos_control_map;

typedef struct macos_element_slot {
    IOHIDElementRef element;
    size_t control_index;
} macos_element_slot;

typedef struct macos_contact_slot {
    IOHIDElementRef collection;
    IOHIDElementRef tip;
    IOHIDElementRef eraser;
    IOHIDElementRef in_range;
    IOHIDElementRef contact_id_element;
    IOHIDElementRef x;
    IOHIDElementRef y;
    IOHIDElementRef pressure;
    IOHIDElementRef tilt_x;
    IOHIDElementRef tilt_y;
    uint32_t native_id;
    int has_native_id;
    int tip_value;
    int eraser_value;
    int range_value;
    int active;
    int32_t x_value;
    int32_t y_value;
    int32_t pressure_value;
    int32_t tilt_x_value;
    int32_t tilt_y_value;
    tactus_contact_tool tool;
} macos_contact_slot;

typedef struct macos_output_map {
    uint32_t id;
    tactus_output_kind kind;
    uint32_t native_type;
    uint32_t native_code;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t report_id;
    uint32_t report_size;
    int32_t min_value;
    int32_t max_value;
    IOHIDElementRef element;
    char name[64];
} macos_output_map;

typedef struct macos_hid_device {
    struct macos_state *owner;
    IOHIDDeviceRef native;
    tactus_device_token *token;
    macos_control_map *controls;
    size_t control_count;
    size_t control_capacity;
    macos_element_slot *element_map;
    size_t element_map_capacity;
    macos_contact_slot *contacts;
    size_t contact_count;
    size_t contact_capacity;
    macos_output_map *outputs;
    size_t output_count;
    size_t output_capacity;
} macos_hid_device;

typedef struct macos_gc_device {
    void *controller;
    tactus_device_token *token;
    uint32_t button_ids[15];
    float last_buttons[15];
    uint32_t axis_ids[6];
    float last_axes[6];
    int has_state;
} macos_gc_device;

typedef struct macos_state {
    tactus *core;
    IOHIDManagerRef manager;
    CFRunLoopRef run_loop;
    CFRunLoopSourceRef wake_source;
    _Atomic int wake_pending;
    uint64_t timebase_numer;
    uint64_t timebase_denom;
    macos_hid_device **devices;
    size_t device_count;
    size_t device_capacity;
    int flushing;
    uint8_t key_down[256];
    int caps_locked;
    UInt32 dead_key_state;
    uint32_t pending_high_surrogate;
    int gc_available;
    macos_gc_device gc_devices[8];
    size_t gc_device_count;
} macos_state;

static int32_t macos_clamp_i32(int64_t value) {
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int32_t)value;
}

tactus_control_role tactus_macos_hid_button_to_role(unsigned usage) {
    switch (usage) {
        case 1: return TACTUS_ROLE_POINTER_BUTTON_LEFT;
        case 2: return TACTUS_ROLE_POINTER_BUTTON_RIGHT;
        case 3: return TACTUS_ROLE_POINTER_BUTTON_MIDDLE;
        case 4: return TACTUS_ROLE_POINTER_BUTTON_BACK;
        case 5: return TACTUS_ROLE_POINTER_BUTTON_FORWARD;
        default: return TACTUS_ROLE_NONE;
    }
}

tactus_control_role tactus_macos_hid_usage_to_role(uint32_t usage) {
    if (usage >= 0x04 && usage <= 0x1D) {
        return (tactus_control_role)(TACTUS_ROLE_KEY_A + (usage - 0x04u));
    }
    if (usage >= 0x3A && usage <= 0x45) {
        return (tactus_control_role)(TACTUS_ROLE_KEY_F1 + (usage - 0x3Au));
    }
    switch (usage) {
        case 0x1E: return TACTUS_ROLE_KEY_1;
        case 0x1F: return TACTUS_ROLE_KEY_2;
        case 0x20: return TACTUS_ROLE_KEY_3;
        case 0x21: return TACTUS_ROLE_KEY_4;
        case 0x22: return TACTUS_ROLE_KEY_5;
        case 0x23: return TACTUS_ROLE_KEY_6;
        case 0x24: return TACTUS_ROLE_KEY_7;
        case 0x25: return TACTUS_ROLE_KEY_8;
        case 0x26: return TACTUS_ROLE_KEY_9;
        case 0x27: return TACTUS_ROLE_KEY_0;

        case 0x28: return TACTUS_ROLE_KEY_ENTER;
        case 0x29: return TACTUS_ROLE_KEY_ESCAPE;
        case 0x2A: return TACTUS_ROLE_KEY_BACKSPACE;
        case 0x2B: return TACTUS_ROLE_KEY_TAB;
        case 0x2C: return TACTUS_ROLE_KEY_SPACE;
        case 0x39: return TACTUS_ROLE_KEY_CAPS_LOCK;

        case 0x2D: return TACTUS_ROLE_KEY_MINUS;
        case 0x2E: return TACTUS_ROLE_KEY_EQUAL;
        case 0x2F: return TACTUS_ROLE_KEY_LEFT_BRACKET;
        case 0x30: return TACTUS_ROLE_KEY_RIGHT_BRACKET;
        case 0x31:
        case 0x64: return TACTUS_ROLE_KEY_BACKSLASH;
        case 0x33: return TACTUS_ROLE_KEY_SEMICOLON;
        case 0x34: return TACTUS_ROLE_KEY_APOSTROPHE;
        case 0x35: return TACTUS_ROLE_KEY_GRAVE;
        case 0x36: return TACTUS_ROLE_KEY_COMMA;
        case 0x37: return TACTUS_ROLE_KEY_PERIOD;
        case 0x38: return TACTUS_ROLE_KEY_SLASH;

        case 0x46: return TACTUS_ROLE_KEY_PRINT_SCREEN;
        case 0x47: return TACTUS_ROLE_KEY_SCROLL_LOCK;
        case 0x48: return TACTUS_ROLE_KEY_PAUSE;
        case 0x49: return TACTUS_ROLE_KEY_INSERT;
        case 0x4A: return TACTUS_ROLE_KEY_HOME;
        case 0x4B: return TACTUS_ROLE_KEY_PAGE_UP;
        case 0x4C: return TACTUS_ROLE_KEY_DELETE;
        case 0x4D: return TACTUS_ROLE_KEY_END;
        case 0x4E: return TACTUS_ROLE_KEY_PAGE_DOWN;
        case 0x4F: return TACTUS_ROLE_KEY_RIGHT;
        case 0x50: return TACTUS_ROLE_KEY_LEFT;
        case 0x51: return TACTUS_ROLE_KEY_DOWN;
        case 0x52: return TACTUS_ROLE_KEY_UP;
        case 0x53: return TACTUS_ROLE_KEY_NUM_LOCK;

        case 0x54: return TACTUS_ROLE_KEY_KP_DIVIDE;
        case 0x55: return TACTUS_ROLE_KEY_KP_MULTIPLY;
        case 0x56: return TACTUS_ROLE_KEY_KP_SUBTRACT;
        case 0x57: return TACTUS_ROLE_KEY_KP_ADD;
        case 0x58: return TACTUS_ROLE_KEY_KP_ENTER;
        case 0x59: return TACTUS_ROLE_KEY_KP_1;
        case 0x5A: return TACTUS_ROLE_KEY_KP_2;
        case 0x5B: return TACTUS_ROLE_KEY_KP_3;
        case 0x5C: return TACTUS_ROLE_KEY_KP_4;
        case 0x5D: return TACTUS_ROLE_KEY_KP_5;
        case 0x5E: return TACTUS_ROLE_KEY_KP_6;
        case 0x5F: return TACTUS_ROLE_KEY_KP_7;
        case 0x60: return TACTUS_ROLE_KEY_KP_8;
        case 0x61: return TACTUS_ROLE_KEY_KP_9;
        case 0x62: return TACTUS_ROLE_KEY_KP_0;
        case 0x63: return TACTUS_ROLE_KEY_KP_DECIMAL;
        case 0x65: return TACTUS_ROLE_KEY_MENU;

        case 0xE0: return TACTUS_ROLE_KEY_LEFT_CONTROL;
        case 0xE1: return TACTUS_ROLE_KEY_LEFT_SHIFT;
        case 0xE2: return TACTUS_ROLE_KEY_LEFT_ALT;
        case 0xE3: return TACTUS_ROLE_KEY_LEFT_SUPER;
        case 0xE4: return TACTUS_ROLE_KEY_RIGHT_CONTROL;
        case 0xE5: return TACTUS_ROLE_KEY_RIGHT_SHIFT;
        case 0xE6: return TACTUS_ROLE_KEY_RIGHT_ALT;
        case 0xE7: return TACTUS_ROLE_KEY_RIGHT_SUPER;
        default: return TACTUS_ROLE_NONE;
    }
}

static tactus_control_role macos_gamepad_button_role(uint32_t usage) {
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

static tactus_control_role macos_media_usage_role(uint32_t usage) {
    switch (usage) {
        case 0xB5: return TACTUS_ROLE_MEDIA_NEXT;
        case 0xB6: return TACTUS_ROLE_MEDIA_PREVIOUS;
        case 0xB7: return TACTUS_ROLE_MEDIA_STOP;
        case 0xCD: return TACTUS_ROLE_MEDIA_PLAY_PAUSE;
        case 0xE2: return TACTUS_ROLE_MEDIA_MUTE;
        case 0xE9: return TACTUS_ROLE_MEDIA_VOLUME_UP;
        case 0xEA: return TACTUS_ROLE_MEDIA_VOLUME_DOWN;
        default: return TACTUS_ROLE_NONE;
    }
}

static tactus_control_role macos_element_role(
    uint32_t class_flags, uint32_t page, uint32_t usage, int axis) {
    if (page == MACOS_HID_PAGE_KEYBOARD) {
        return tactus_macos_hid_usage_to_role(usage);
    }
    if (page == MACOS_HID_PAGE_BUTTON) {
        if ((class_flags & TACTUS_DEVICE_CLASS_POINTER) != 0) {
            return tactus_macos_hid_button_to_role(usage);
        }
        if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0) {
            return macos_gamepad_button_role(usage);
        }
        return TACTUS_ROLE_NONE;
    }
    if (page == MACOS_HID_PAGE_CONSUMER) {
        if (usage == MACOS_HID_USAGE_CONSUMER_AC_PAN) {
            return axis ? TACTUS_ROLE_WHEEL_X : TACTUS_ROLE_NONE;
        }
        return macos_media_usage_role(usage);
    }
    if (page == MACOS_HID_PAGE_GENERIC_DESKTOP) {
        if ((class_flags & TACTUS_DEVICE_CLASS_POINTER) != 0) {
            if (usage == MACOS_HID_USAGE_GD_X) return TACTUS_ROLE_POINTER_X;
            if (usage == MACOS_HID_USAGE_GD_Y) return TACTUS_ROLE_POINTER_Y;
            if (usage == MACOS_HID_USAGE_GD_WHEEL) return TACTUS_ROLE_WHEEL_Y;
        }
        if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0 &&
            !axis) {
            return TACTUS_ROLE_NONE;
        }
        if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0) {
            switch (usage) {
                case MACOS_HID_USAGE_GD_X:
                    return TACTUS_ROLE_GAMEPAD_LEFT_STICK_X;
                case MACOS_HID_USAGE_GD_Y:
                    return TACTUS_ROLE_GAMEPAD_LEFT_STICK_Y;
                case MACOS_HID_USAGE_GD_RX:
                    return TACTUS_ROLE_GAMEPAD_RIGHT_STICK_X;
                case MACOS_HID_USAGE_GD_RY:
                    return TACTUS_ROLE_GAMEPAD_RIGHT_STICK_Y;
                case MACOS_HID_USAGE_GD_Z:
                    return TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER;
                case MACOS_HID_USAGE_GD_RZ:
                    return TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER;
                default:
                    break;
            }
        }
        if ((class_flags & (TACTUS_DEVICE_CLASS_JOYSTICK |
                            TACTUS_DEVICE_CLASS_MULTI_AXIS)) != 0) {
            switch (usage) {
                case MACOS_HID_USAGE_GD_X: return TACTUS_ROLE_JOYSTICK_X;
                case MACOS_HID_USAGE_GD_Y: return TACTUS_ROLE_JOYSTICK_Y;
                case MACOS_HID_USAGE_GD_Z: return TACTUS_ROLE_JOYSTICK_Z;
                case MACOS_HID_USAGE_GD_RX: return TACTUS_ROLE_JOYSTICK_RX;
                case MACOS_HID_USAGE_GD_RY: return TACTUS_ROLE_JOYSTICK_RY;
                case MACOS_HID_USAGE_GD_RZ: return TACTUS_ROLE_JOYSTICK_RZ;
                case MACOS_HID_USAGE_GD_SLIDER:
                    return TACTUS_ROLE_JOYSTICK_SLIDER;
                case MACOS_HID_USAGE_GD_DIAL:
                    return TACTUS_ROLE_JOYSTICK_DIAL;
                case MACOS_HID_USAGE_GD_WHEEL:
                    return TACTUS_ROLE_JOYSTICK_WHEEL;
                default: break;
            }
        }
        return TACTUS_ROLE_NONE;
    }
    return TACTUS_ROLE_NONE;
}

static uint32_t macos_top_level_class(uint32_t page, uint32_t usage) {
    if (page == MACOS_HID_PAGE_GENERIC_DESKTOP) {
        switch (usage) {
            case MACOS_HID_USAGE_GD_POINTER:
            case MACOS_HID_USAGE_GD_MOUSE:
                return TACTUS_DEVICE_CLASS_POINTER;
            case MACOS_HID_USAGE_GD_KEYBOARD:
            case MACOS_HID_USAGE_GD_KEYPAD:
                return TACTUS_DEVICE_CLASS_KEYBOARD;
            case MACOS_HID_USAGE_GD_JOYSTICK:
                return TACTUS_DEVICE_CLASS_JOYSTICK;
            case MACOS_HID_USAGE_GD_GAMEPAD:
                return TACTUS_DEVICE_CLASS_GAMEPAD;
            case MACOS_HID_USAGE_GD_MULTIAXIS:
                return TACTUS_DEVICE_CLASS_MULTI_AXIS;
            case MACOS_HID_USAGE_GD_SYSTEM_CONTROL:
                return TACTUS_DEVICE_CLASS_OTHER;
            default:
                return 0;
        }
    }
    if (page == MACOS_HID_PAGE_CONSUMER &&
        usage == MACOS_HID_USAGE_CONSUMER_CONTROL) {
        return TACTUS_DEVICE_CLASS_MEDIA;
    }
    if (page == MACOS_HID_PAGE_DIGITIZER &&
        (usage == MACOS_HID_USAGE_DIGITIZER ||
         usage == MACOS_HID_USAGE_DIGITIZER_PEN ||
         usage == MACOS_HID_USAGE_DIGITIZER_TOUCH_SCREEN ||
         usage == MACOS_HID_USAGE_DIGITIZER_TOUCH_PAD)) {
        return TACTUS_DEVICE_CLASS_TABLET;
    }
    return 0;
}

static uint32_t macos_property_u32(IOHIDDeviceRef device, CFStringRef key) {
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID()) return 0;
    int32_t number = 0;
    if (!CFNumberGetValue((CFNumberRef)value, kCFNumberSInt32Type, &number)) {
        return 0;
    }
    return (uint32_t)number;
}

static void macos_property_string(
    IOHIDDeviceRef device, CFStringRef key, char *out, size_t capacity) {
    if (!out || capacity == 0) return;
    out[0] = '\0';
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    if (!value || CFGetTypeID(value) != CFStringGetTypeID()) return;
    if (!CFStringGetCString(
            (CFStringRef)value, out, (CFIndex)capacity,
            kCFStringEncodingUTF8)) {
        out[0] = '\0';
    }
}

static uint64_t macos_value_timestamp(
    const macos_state *st, IOHIDValueRef value) {
    const uint64_t ticks = (uint64_t)IOHIDValueGetTimeStamp(value);
    if (ticks == 0 || !st || st->timebase_denom == 0 ||
        st->timebase_numer == 0) {
        return 0;
    }
    return (ticks / st->timebase_denom) * st->timebase_numer +
           ((ticks % st->timebase_denom) * st->timebase_numer) /
               st->timebase_denom;
}

static int macos_convert_value(
    const macos_control_map *control, CFIndex raw, int32_t *out) {
    if (!out) return 0;
    switch (control->kind) {
        case TACTUS_CONTROL_KIND_BUTTON:
            *out = raw != 0 ? 1 : 0;
            return 1;
        case TACTUS_CONTROL_KIND_SWITCH:
            *out = raw != 0 ? 1 : 0;
            return 1;
        case TACTUS_CONTROL_KIND_HAT:
            if (raw >= 0 && raw <= 7) {
                *out = (int32_t)raw + 1;
            } else {
                *out = control->target_min > 0 ? control->target_min : 0;
            }
            return 1;
        case TACTUS_CONTROL_KIND_RELATIVE_AXIS: {
            int64_t value = (int64_t)raw;
            if (control->scale_120) value *= 120;
            *out = macos_clamp_i32(value);
            return 1;
        }
        case TACTUS_CONTROL_KIND_ABSOLUTE_AXIS:
            return tactus_normalize_axis(
                (int64_t)raw,
                control->logical_min,
                control->logical_max,
                control->target_min,
                control->target_max,
                out);
        default:
            return 0;
    }
}

static void macos_free_hid_device(macos_hid_device *dev) {
    if (!dev) return;
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].element) {
            CFRelease(dev->controls[i].element);
        }
    }
    for (size_t i = 0; i < dev->output_count; ++i) {
        if (dev->outputs[i].element) {
            CFRelease(dev->outputs[i].element);
        }
    }
    free(dev->controls);
    free(dev->element_map);
    free(dev->contacts);
    free(dev->outputs);
    free(dev);
}

static size_t macos_element_hash(IOHIDElementRef element) {
    uintptr_t bits = (uintptr_t)element;
    bits ^= bits >> 33;
    bits *= (uintptr_t)0xff51afd7ed558ccdULL;
    bits ^= bits >> 33;
    return (size_t)bits;
}

static int macos_build_element_map(macos_hid_device *dev) {
    if (dev->control_count == 0) return 0;
    if (dev->control_count > SIZE_MAX / 2u) return -1;
    size_t capacity = 16;
    while (capacity < dev->control_count * 2u) {
        if (capacity > SIZE_MAX / 2u) return -1;
        capacity *= 2u;
    }
    macos_element_slot *slots = (macos_element_slot *)calloc(
        capacity, sizeof(*slots));
    if (!slots) return -1;
    for (size_t i = 0; i < dev->control_count; ++i) {
        IOHIDElementRef element = dev->controls[i].element;
        if (!element) continue;
        size_t index = macos_element_hash(element) & (capacity - 1u);
        while (slots[index].element) {
            if (slots[index].element == element) break;
            index = (index + 1u) & (capacity - 1u);
        }
        slots[index].element = element;
        slots[index].control_index = i;
    }
    free(dev->element_map);
    dev->element_map = slots;
    dev->element_map_capacity = capacity;
    return 0;
}

static macos_control_map *macos_find_control(
    macos_hid_device *dev, IOHIDElementRef element) {
    if (!dev || !element) return NULL;
    if (dev->element_map && dev->element_map_capacity) {
        const size_t mask = dev->element_map_capacity - 1u;
        size_t index = macos_element_hash(element) & mask;
        for (size_t probe = 0; probe < dev->element_map_capacity; ++probe) {
            const macos_element_slot *slot = &dev->element_map[index];
            if (!slot->element) return NULL;
            if (slot->element == element) {
                if (slot->control_index < dev->control_count) {
                    return &dev->controls[slot->control_index];
                }
                return NULL;
            }
            index = (index + 1u) & mask;
        }
        return NULL;
    }
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].element == element) return &dev->controls[i];
    }
    return NULL;
}

static macos_hid_device *macos_find_device(
    macos_state *st, IOHIDDeviceRef native) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i] && st->devices[i]->native == native) {
            return st->devices[i];
        }
    }
    return NULL;
}

static int macos_add_control(
    macos_hid_device *dev,
    tactus_control_desc **descs,
    size_t *count,
    size_t *capacity,
    const tactus_control_desc *desc,
    const macos_control_map *map) {
    if (*count == *capacity) {
        const size_t next = *capacity ? *capacity * 2 : 32;
        tactus_control_desc *new_descs =
            (tactus_control_desc *)malloc(next * sizeof(*new_descs));
        macos_control_map *new_map =
            (macos_control_map *)malloc(next * sizeof(*new_map));
        if (!new_descs || !new_map) {
            free(new_descs);
            free(new_map);
            return -1;
        }
        if (*count > 0) {
            memcpy(new_descs, *descs, *count * sizeof(*new_descs));
            memcpy(new_map, dev->controls, *count * sizeof(*new_map));
        }
        free(*descs);
        free(dev->controls);
        *descs = new_descs;
        dev->controls = new_map;
        dev->control_capacity = next;
        *capacity = next;
    }
    tactus_control_desc copy = *desc;
    copy.flags &= ~(uint32_t)TACTUS_CONTROL_FLAG_VALUE_VALID;
    (*descs)[*count] = copy;
    macos_control_map map_copy = *map;
    map_copy.id = (uint32_t)(*count) + 1;
    dev->controls[*count] = map_copy;
    ++*count;
    dev->control_count = *count;
    return 0;
}

static const char *macos_control_name(
    uint32_t class_flags, uint32_t page, tactus_control_kind kind) {
    if (page == MACOS_HID_PAGE_KEYBOARD) return "macOS Keyboard Key";
    if (page == MACOS_HID_PAGE_CONSUMER) return "macOS Media Control";
    if (page == MACOS_HID_PAGE_DIGITIZER) return "macOS Digitizer Control";
    if (kind == TACTUS_CONTROL_KIND_HAT) return "macOS HID Hat";
    if (kind == TACTUS_CONTROL_KIND_RELATIVE_AXIS) {
        return "macOS HID Relative Axis";
    }
    if (kind == TACTUS_CONTROL_KIND_ABSOLUTE_AXIS) {
        return "macOS HID Absolute Axis";
    }
    if ((class_flags & TACTUS_DEVICE_CLASS_POINTER) != 0) {
        return "macOS Pointer Button";
    }
    if ((class_flags & TACTUS_DEVICE_CLASS_GAMEPAD) != 0) {
        return "macOS Gamepad Button";
    }
    return "macOS HID Button";
}

static int macos_build_control(
    IOHIDDeviceRef native,
    macos_hid_device *dev,
    tactus_control_desc **descs,
    size_t *count,
    size_t *capacity,
    IOHIDElementRef element,
    uint32_t class_flags) {
    const uint32_t page = IOHIDElementGetUsagePage(element);
    const uint32_t usage = IOHIDElementGetUsage(element);
    if (page == 0 || usage == 0) return 0;
    const IOHIDElementType type = IOHIDElementGetType(element);
    const int type_number = (int)type;
    /* Input Misc/Button/Axis only; skip scan codes, output, feature, and
     * collection elements. */
    if (type_number < 1 || type_number > 3) return 0;

    const CFIndex logical_min_raw = IOHIDElementGetLogicalMin(element);
    const CFIndex logical_max_raw = IOHIDElementGetLogicalMax(element);
    if (logical_min_raw < INT32_MIN || logical_min_raw > INT32_MAX ||
        logical_max_raw < INT32_MIN || logical_max_raw > INT32_MAX) {
        return 0;
    }
    const int32_t logical_min = (int32_t)logical_min_raw;
    const int32_t logical_max = (int32_t)logical_max_raw;

    tactus_control_kind kind = TACTUS_CONTROL_KIND_BUTTON;
    tactus_control_role role = TACTUS_ROLE_NONE;
    int32_t target_min = 0;
    int32_t target_max = 1;
    int32_t neutral = 0;
    int scale_120 = 0;
    uint32_t flags = 0;
    const char *unit = NULL;
    if (page == MACOS_HID_PAGE_GENERIC_DESKTOP &&
        usage == MACOS_HID_USAGE_GD_HAT_SWITCH) {
        kind = TACTUS_CONTROL_KIND_HAT;
        target_min = 0;
        target_max = 8;
        neutral = 0;
    } else if (page == MACOS_HID_PAGE_CONSUMER &&
               usage == MACOS_HID_USAGE_CONSUMER_AC_PAN) {
        kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS;
        role = TACTUS_ROLE_WHEEL_X;
        target_min = INT32_MIN;
        target_max = INT32_MAX;
        neutral = 0;
        scale_120 = 1;
        unit = "120 per detent";
    } else if (type == kIOHIDElementTypeInput_Button ||
               page == MACOS_HID_PAGE_KEYBOARD ||
               page == MACOS_HID_PAGE_BUTTON ||
               (page == MACOS_HID_PAGE_DIGITIZER &&
                usage == MACOS_HID_USAGE_DIGITIZER_TIP_SWITCH)) {
        kind = TACTUS_CONTROL_KIND_BUTTON;
        target_min = 0;
        target_max = 1;
        neutral = 0;
        role = macos_element_role(class_flags, page, usage, 0);
    } else if (type == kIOHIDElementTypeInput_Axis ||
               type == kIOHIDElementTypeInput_Misc) {
        const int relative = IOHIDElementIsRelative(element) != 0;
        role = macos_element_role(class_flags, page, usage, 1);
        if (relative) {
            kind = TACTUS_CONTROL_KIND_RELATIVE_AXIS;
            target_min = INT32_MIN;
            target_max = INT32_MAX;
            neutral = 0;
            unit = "count";
            if (page == MACOS_HID_PAGE_GENERIC_DESKTOP &&
                usage == MACOS_HID_USAGE_GD_WHEEL) {
                scale_120 = 1;
                unit = "120 per detent";
            }
        } else {
            if (logical_max <= logical_min) return 0;
            kind = TACTUS_CONTROL_KIND_ABSOLUTE_AXIS;
            const int bipolar = logical_min < 0 && logical_max > 0;
            target_min = bipolar ? -TACTUS_AXIS_FULL_SCALE : 0;
            target_max = TACTUS_AXIS_FULL_SCALE;
            neutral = 0;
            unit = "normalized";
            flags = bipolar ? TACTUS_CONTROL_FLAG_BIPOLAR : 0;
        }
    } else {
        return 0;
    }
    macos_control_map map;
    memset(&map, 0, sizeof(map));
    map.element = element;
    CFRetain(element);
    map.usage_page = page;
    map.usage = usage;
    map.native_code = ((page & 0xFFFFu) << 16) | (usage & 0xFFFFu);
    map.kind = kind;
    map.role = role;
    map.logical_min = logical_min;
    map.logical_max = logical_max;
    map.target_min = target_min;
    map.target_max = target_max;
    map.scale_120 = scale_120;

    tactus_control_desc desc;
    memset(&desc, 0, sizeof(desc));
    desc.kind = kind;
    desc.flags = flags;
    desc.role = role;
    desc.usage_page = page;
    desc.usage = usage;
    desc.native_type = MACOS_NATIVE_HID;
    desc.native_code = map.native_code;
    desc.min_value = target_min;
    desc.max_value = target_max;
    desc.neutral_value = neutral;
    desc.initial_value = neutral;
    desc.initial_valid = 0;
    desc.name = macos_control_name(class_flags, page, kind);
    desc.unit = unit;

    if (kind != TACTUS_CONTROL_KIND_RELATIVE_AXIS) {
        IOHIDValueRef value = NULL;
        if (IOHIDDeviceGetValue(native, element, &value) ==
                kIOReturnSuccess &&
            value) {
            int32_t initial = neutral;
            if (macos_convert_value(&map, IOHIDValueGetIntegerValue(value),
                                    &initial)) {
                desc.initial_value = initial;
                desc.initial_valid = 1;
                map.has_last = 1;
                map.last_value = initial;
            }
        }
    }

    if (macos_add_control(
            dev, descs, count, capacity, &desc, &map) != 0) {
        CFRelease(element);
        return -1;
    }
    return 1;
}

static IOHIDElementRef macos_contact_collection(
    IOHIDElementRef element, uint32_t *usage_out) {
    IOHIDElementRef current = element;
    for (int depth = 0; depth < 8; ++depth) {
        IOHIDElementRef parent = IOHIDElementGetParent(current);
        if (!parent) break;
        if (IOHIDElementGetType(parent) == kIOHIDElementTypeCollection &&
            IOHIDElementGetUsagePage(parent) == MACOS_HID_PAGE_DIGITIZER) {
            const uint32_t usage = IOHIDElementGetUsage(parent);
            if (usage == MACOS_HID_USAGE_DIGITIZER ||
                usage == MACOS_HID_USAGE_DIGITIZER_PEN ||
                usage == MACOS_HID_USAGE_DIGITIZER_TOUCH_SCREEN ||
                usage == MACOS_HID_USAGE_DIGITIZER_TOUCH_PAD ||
                usage == MACOS_HID_USAGE_DIGITIZER_STYLUS ||
                usage == MACOS_HID_USAGE_DIGITIZER_PUCK ||
                usage == MACOS_HID_USAGE_DIGITIZER_FINGER) {
                if (usage_out) *usage_out = usage;
                return parent;
            }
        }
        current = parent;
    }
    return NULL;
}

static macos_contact_slot *macos_contact_slot_for(
    macos_hid_device *dev, IOHIDElementRef collection, uint32_t usage) {
    for (size_t i = 0; i < dev->contact_count; ++i) {
        if (dev->contacts[i].collection == collection) {
            return &dev->contacts[i];
        }
    }
    if (dev->contact_count == dev->contact_capacity) {
        const size_t next = dev->contact_capacity ? dev->contact_capacity * 2 : 4;
        macos_contact_slot *grown = (macos_contact_slot *)realloc(
            dev->contacts, next * sizeof(*grown));
        if (!grown) return NULL;
        memset(grown + dev->contact_capacity, 0,
               (next - dev->contact_capacity) * sizeof(*grown));
        dev->contacts = grown;
        dev->contact_capacity = next;
    }
    macos_contact_slot *slot = &dev->contacts[dev->contact_count++];
    memset(slot, 0, sizeof(*slot));
    slot->collection = collection;
    slot->tool = (usage == MACOS_HID_USAGE_DIGITIZER_FINGER ||
                  usage == MACOS_HID_USAGE_DIGITIZER_TOUCH_SCREEN ||
                  usage == MACOS_HID_USAGE_DIGITIZER_TOUCH_PAD)
        ? TACTUS_CONTACT_TOOL_FINGER : TACTUS_CONTACT_TOOL_PEN;
    return slot;
}

static void macos_scan_contact_element(
    macos_hid_device *dev, IOHIDElementRef element) {
    const IOHIDElementType type = IOHIDElementGetType(element);
    const int type_number = (int)type;
    if (type_number < 1 || type_number > 3) return;
    const uint32_t page = IOHIDElementGetUsagePage(element);
    const uint32_t usage = IOHIDElementGetUsage(element);
    if (page == 0 || usage == 0) return;
    uint32_t collection_usage = 0;
    IOHIDElementRef collection =
        macos_contact_collection(element, &collection_usage);
    if (!collection) return;
    macos_contact_slot *slot =
        macos_contact_slot_for(dev, collection, collection_usage);
    if (!slot) return;
    if (page == MACOS_HID_PAGE_GENERIC_DESKTOP) {
        if (usage == MACOS_HID_USAGE_GD_X && !slot->x) slot->x = element;
        if (usage == MACOS_HID_USAGE_GD_Y && !slot->y) slot->y = element;
    } else if (page == MACOS_HID_PAGE_DIGITIZER) {
        switch (usage) {
            case MACOS_HID_USAGE_DIGITIZER_TIP_SWITCH:
                if (!slot->tip) slot->tip = element;
                break;
            case MACOS_HID_USAGE_DIGITIZER_ERASER:
                if (!slot->eraser) slot->eraser = element;
                break;
            case MACOS_HID_USAGE_DIGITIZER_IN_RANGE:
                if (!slot->in_range) slot->in_range = element;
                break;
            case MACOS_HID_USAGE_DIGITIZER_CONTACT_ID:
                if (!slot->contact_id_element) {
                    slot->contact_id_element = element;
                }
                break;
            case MACOS_HID_USAGE_DIGITIZER_PRESSURE:
                if (!slot->pressure) slot->pressure = element;
                break;
            case MACOS_HID_USAGE_DIGITIZER_TILT_X:
                if (!slot->tilt_x) slot->tilt_x = element;
                break;
            case MACOS_HID_USAGE_DIGITIZER_TILT_Y:
                if (!slot->tilt_y) slot->tilt_y = element;
                break;
            default:
                break;
        }
    }
}

static int macos_add_output(
    macos_hid_device *dev, const macos_output_map *map) {
    if (dev->output_count == dev->output_capacity) {
        const size_t next = dev->output_capacity ? dev->output_capacity * 2 : 4;
        macos_output_map *grown = (macos_output_map *)realloc(
            dev->outputs, next * sizeof(*grown));
        if (!grown) return -1;
        dev->outputs = grown;
        dev->output_capacity = next;
    }
    macos_output_map copy = *map;
    copy.id = (uint32_t)dev->output_count + 1u;
    dev->outputs[dev->output_count++] = copy;
    return 0;
}

static int macos_scan_output_element(
    macos_hid_device *dev, IOHIDElementRef element) {
    const IOHIDElementType type = IOHIDElementGetType(element);
    const int is_output = type == kIOHIDElementTypeOutput;
    const int is_feature = type == kIOHIDElementTypeFeature;
    if (!is_output && !is_feature) return 0;
    const uint32_t page = IOHIDElementGetUsagePage(element);
    const uint32_t usage = IOHIDElementGetUsage(element);
    if (page == 0 || usage == 0) return 0;
    const uint32_t report_id = IOHIDElementGetReportID(element);
    const uint32_t report_bits =
        IOHIDElementGetReportSize(element) * IOHIDElementGetReportCount(element);
    const uint32_t report_size = (report_bits + 7u) / 8u;
    if (page == MACOS_HID_PAGE_LED) {
        macos_output_map map;
        memset(&map, 0, sizeof(map));
        map.kind = TACTUS_OUTPUT_KIND_LED;
        map.native_type = is_output
            ? MACOS_NATIVE_HID_OUTPUT_LED : MACOS_NATIVE_HID_FEATURE_LED;
        map.native_code = usage;
        map.usage_page = page;
        map.usage = usage;
        map.report_id = report_id;
        map.report_size = report_size > 1u ? report_size : 1u;
        map.min_value = 0;
        map.max_value = 1;
        map.element = element;
        CFRetain(element);
        snprintf(map.name, sizeof(map.name), "macOS HID LED 0x%02X", usage);
        if (macos_add_output(dev, &map) != 0) {
            CFRelease(element);
            return -1;
        }
    }
    const tactus_output_kind report_kind = is_output
        ? TACTUS_OUTPUT_KIND_OUTPUT_REPORT : TACTUS_OUTPUT_KIND_FEATURE_REPORT;
    for (size_t i = 0; i < dev->output_count; ++i) {
        if (dev->outputs[i].kind == report_kind &&
            dev->outputs[i].native_code == report_id) {
            return 0;
        }
    }
    macos_output_map map;
    memset(&map, 0, sizeof(map));
    map.kind = report_kind;
    map.native_type = is_output
        ? MACOS_NATIVE_HID_OUTPUT_REPORT
        : MACOS_NATIVE_HID_FEATURE_REPORT;
    map.native_code = report_id;
    map.usage_page = page;
    map.usage = usage;
    map.report_id = report_id;
    map.report_size = report_size;
    map.min_value = 0;
    map.max_value = 0;
    map.element = NULL;
    snprintf(map.name, sizeof(map.name), "%s %u",
             is_output ? "macOS HID Output Report" : "macOS HID Feature Report",
             (unsigned)report_id);
    return macos_add_output(dev, &map);
}

static int macos_read_element_raw(
    IOHIDDeviceRef native, IOHIDElementRef element, CFIndex *out) {
    if (!native || !element || !out) return 0;
    IOHIDValueRef value = NULL;
    if (IOHIDDeviceGetValue(native, element, &value) != kIOReturnSuccess ||
        !value) {
        return 0;
    }
    *out = IOHIDValueGetIntegerValue(value);
    return 1;
}

static int macos_normalize_contact_axis(
    IOHIDElementRef element, CFIndex raw, int tilt, int32_t *out) {
    if (!element || !out) return 0;
    const CFIndex min_raw = IOHIDElementGetLogicalMin(element);
    const CFIndex max_raw = IOHIDElementGetLogicalMax(element);
    if (min_raw < INT32_MIN || min_raw > INT32_MAX ||
        max_raw < INT32_MIN || max_raw > INT32_MAX) {
        return 0;
    }
    const int32_t lmin = (int32_t)min_raw;
    const int32_t lmax = (int32_t)max_raw;
    if (lmax <= lmin) return 0;
    if (tilt) {
        if (lmin < 0 && lmax > 0) {
            return tactus_normalize_axis(
                (int64_t)raw, lmin, lmax,
                -TACTUS_AXIS_FULL_SCALE, TACTUS_AXIS_FULL_SCALE, out);
        }
        int32_t unsigned_value = 0;
        if (!tactus_normalize_axis(
                (int64_t)raw, lmin, lmax, 0,
                TACTUS_AXIS_FULL_SCALE, &unsigned_value)) {
            return 0;
        }
        *out = unsigned_value * 2 - TACTUS_AXIS_FULL_SCALE;
        return 1;
    }
    return tactus_normalize_axis(
        (int64_t)raw, lmin, lmax, 0, TACTUS_AXIS_FULL_SCALE, out);
}

static void macos_init_contacts(
    IOHIDDeviceRef native, macos_hid_device *dev) {
    for (size_t i = 0; i < dev->contact_count; ++i) {
        macos_contact_slot *slot = &dev->contacts[i];
        CFIndex raw = 0;
        if (slot->tip && macos_read_element_raw(native, slot->tip, &raw)) {
            slot->tip_value = raw != 0;
        }
        if (slot->eraser &&
            macos_read_element_raw(native, slot->eraser, &raw)) {
            slot->eraser_value = raw != 0;
        }
        if (slot->in_range &&
            macos_read_element_raw(native, slot->in_range, &raw)) {
            slot->range_value = raw != 0;
        }
        if (slot->contact_id_element &&
            macos_read_element_raw(native, slot->contact_id_element, &raw)) {
            slot->native_id = (uint32_t)raw;
            slot->has_native_id = 1;
        }
        if (slot->x && macos_read_element_raw(native, slot->x, &raw)) {
            (void)macos_normalize_contact_axis(slot->x, raw, 0, &slot->x_value);
        }
        if (slot->y && macos_read_element_raw(native, slot->y, &raw)) {
            (void)macos_normalize_contact_axis(slot->y, raw, 0, &slot->y_value);
        }
        if (slot->pressure &&
            macos_read_element_raw(native, slot->pressure, &raw)) {
            (void)macos_normalize_contact_axis(
                slot->pressure, raw, 0, &slot->pressure_value);
        }
        if (slot->tilt_x &&
            macos_read_element_raw(native, slot->tilt_x, &raw)) {
            (void)macos_normalize_contact_axis(
                slot->tilt_x, raw, 1, &slot->tilt_x_value);
        }
        if (slot->tilt_y &&
            macos_read_element_raw(native, slot->tilt_y, &raw)) {
            (void)macos_normalize_contact_axis(
                slot->tilt_y, raw, 1, &slot->tilt_y_value);
        }
    }
}

static uint32_t macos_contact_id(const macos_contact_slot *slot, size_t index) {
    if (slot->has_native_id && slot->native_id != UINT32_MAX) {
        return slot->native_id + 1u;
    }
    return (uint32_t)index + 1u;
}

static void macos_emit_contact(
    macos_state *st, macos_hid_device *dev, size_t index,
    const macos_contact_slot *slot, tactus_contact_phase phase,
    uint32_t contact_id, uint64_t timestamp) {
    if (!dev->token || !st->core) return;
    const tactus_contact_event event = {
        .contact_id = contact_id,
        .phase = phase,
        .tool = slot->eraser_value
            ? TACTUS_CONTACT_TOOL_ERASER : slot->tool,
        .x = slot->x_value,
        .y = slot->y_value,
        .pressure = slot->pressure_value,
        .tilt_x = slot->tilt_x_value,
        .tilt_y = slot->tilt_y_value,
    };
    (void)index;
    tactus_core_submit_contact(
        st->core, dev->token, timestamp, 0, &event);
}

static void macos_handle_contact_element(
    macos_state *st, macos_hid_device *dev, IOHIDElementRef element,
    CFIndex raw, uint64_t timestamp) {
    if (st->flushing) return;
    enum {
        MACOS_CONTACT_NONE = 0,
        MACOS_CONTACT_TIP,
        MACOS_CONTACT_ERASER,
        MACOS_CONTACT_RANGE,
        MACOS_CONTACT_ID,
        MACOS_CONTACT_X,
        MACOS_CONTACT_Y,
        MACOS_CONTACT_PRESSURE,
        MACOS_CONTACT_TILT_X,
        MACOS_CONTACT_TILT_Y
    };
    int field = MACOS_CONTACT_NONE;
    size_t index = 0;
    for (size_t i = 0; i < dev->contact_count; ++i) {
        macos_contact_slot *slot = &dev->contacts[i];
        if (element == slot->tip) { field = MACOS_CONTACT_TIP; index = i; break; }
        if (element == slot->eraser) { field = MACOS_CONTACT_ERASER; index = i; break; }
        if (element == slot->in_range) { field = MACOS_CONTACT_RANGE; index = i; break; }
        if (element == slot->contact_id_element) { field = MACOS_CONTACT_ID; index = i; break; }
        if (element == slot->x) { field = MACOS_CONTACT_X; index = i; break; }
        if (element == slot->y) { field = MACOS_CONTACT_Y; index = i; break; }
        if (element == slot->pressure) { field = MACOS_CONTACT_PRESSURE; index = i; break; }
        if (element == slot->tilt_x) { field = MACOS_CONTACT_TILT_X; index = i; break; }
        if (element == slot->tilt_y) { field = MACOS_CONTACT_TILT_Y; index = i; break; }
    }
    if (field == MACOS_CONTACT_NONE) return;
    macos_contact_slot *slot = &dev->contacts[index];
    switch (field) {
        case MACOS_CONTACT_TIP:
            slot->tip_value = raw != 0;
            break;
        case MACOS_CONTACT_ERASER:
            slot->eraser_value = raw != 0;
            break;
        case MACOS_CONTACT_RANGE:
            slot->range_value = raw != 0;
            break;
        case MACOS_CONTACT_ID: {
            const uint32_t new_id = (uint32_t)raw;
            if (slot->has_native_id && slot->native_id != new_id &&
                slot->active) {
                const uint32_t old_contact =
                    macos_contact_id(slot, index);
                macos_emit_contact(
                    st, dev, index, slot, TACTUS_CONTACT_PHASE_CANCEL,
                    old_contact, timestamp);
                slot->active = 0;
            }
            slot->native_id = new_id;
            slot->has_native_id = 1;
            break;
        }
        case MACOS_CONTACT_X:
            (void)macos_normalize_contact_axis(element, raw, 0, &slot->x_value);
            break;
        case MACOS_CONTACT_Y:
            (void)macos_normalize_contact_axis(element, raw, 0, &slot->y_value);
            break;
        case MACOS_CONTACT_PRESSURE:
            (void)macos_normalize_contact_axis(
                element, raw, 0, &slot->pressure_value);
            break;
        case MACOS_CONTACT_TILT_X:
            (void)macos_normalize_contact_axis(
                element, raw, 1, &slot->tilt_x_value);
            break;
        case MACOS_CONTACT_TILT_Y:
            (void)macos_normalize_contact_axis(
                element, raw, 1, &slot->tilt_y_value);
            break;
        default:
            return;
    }
    const int has_tip = slot->tip || slot->eraser;
    const int has_signal = has_tip || slot->in_range;
    if (!has_signal) return;
    const int present = has_tip
        ? (slot->tip_value || slot->eraser_value) : slot->range_value;
    const uint32_t contact_id = macos_contact_id(slot, index);
    if (present && !slot->active) {
        slot->active = 1;
        macos_emit_contact(
            st, dev, index, slot, TACTUS_CONTACT_PHASE_BEGIN,
            contact_id, timestamp);
    } else if (present && slot->active) {
        macos_emit_contact(
            st, dev, index, slot, TACTUS_CONTACT_PHASE_UPDATE,
            contact_id, timestamp);
    } else if (!present && slot->active) {
        slot->active = 0;
        macos_emit_contact(
            st, dev, index, slot, TACTUS_CONTACT_PHASE_END,
            contact_id, timestamp);
    }
}

static uint8_t macos_hid_usage_to_vk(uint32_t usage) {
    switch (usage) {
        case 0x04: return 0x00; case 0x05: return 0x0B;
        case 0x06: return 0x08; case 0x07: return 0x02;
        case 0x08: return 0x0E; case 0x09: return 0x03;
        case 0x0A: return 0x05; case 0x0B: return 0x04;
        case 0x0C: return 0x22; case 0x0D: return 0x26;
        case 0x0E: return 0x28; case 0x0F: return 0x25;
        case 0x10: return 0x2E; case 0x11: return 0x2D;
        case 0x12: return 0x1F; case 0x13: return 0x23;
        case 0x14: return 0x0C; case 0x15: return 0x0F;
        case 0x16: return 0x01; case 0x17: return 0x11;
        case 0x18: return 0x20; case 0x19: return 0x09;
        case 0x1A: return 0x0D; case 0x1B: return 0x07;
        case 0x1C: return 0x10; case 0x1D: return 0x06;
        case 0x1E: return 0x12; case 0x1F: return 0x13;
        case 0x20: return 0x14; case 0x21: return 0x15;
        case 0x22: return 0x17; case 0x23: return 0x16;
        case 0x24: return 0x1A; case 0x25: return 0x1C;
        case 0x26: return 0x19; case 0x27: return 0x1D;
        case 0x28: return 0x24; case 0x29: return 0x35;
        case 0x2A: return 0x33; case 0x2B: return 0x30;
        case 0x2C: return 0x31; case 0x2D: return 0x1B;
        case 0x2E: return 0x18; case 0x2F: return 0x21;
        case 0x30: return 0x1E; case 0x31: return 0x2A;
        case 0x32: return 0x64; case 0x33: return 0x29;
        case 0x34: return 0x27; case 0x35: return 0x32;
        case 0x36: return 0x2B; case 0x37: return 0x2F;
        case 0x38: return 0x2C; case 0x39: return 0x39;
        case 0x3A: return 0x7A; case 0x3B: return 0x78;
        case 0x3C: return 0x63; case 0x3D: return 0x76;
        case 0x3E: return 0x60; case 0x3F: return 0x61;
        case 0x40: return 0x62; case 0x41: return 0x64;
        case 0x42: return 0x65; case 0x43: return 0x6D;
        case 0x44: return 0x67; case 0x45: return 0x6F;
        case 0x46: return 0x69; case 0x47: return 0x6B;
        case 0x48: return 0x71; case 0x49: return 0x72;
        case 0x4A: return 0x73; case 0x4B: return 0x74;
        case 0x4C: return 0x75; case 0x4D: return 0x77;
        case 0x4E: return 0x79; case 0x4F: return 0x7C;
        case 0x50: return 0x7B; case 0x51: return 0x7D;
        case 0x52: return 0x7E; case 0x53: return 0x47;
        case 0x54: return 0x4B; case 0x55: return 0x43;
        case 0x56: return 0x4E; case 0x57: return 0x45;
        case 0x58: return 0x4C; case 0x59: return 0x53;
        case 0x5A: return 0x54; case 0x5B: return 0x55;
        case 0x5C: return 0x56; case 0x5D: return 0x57;
        case 0x5E: return 0x58; case 0x5F: return 0x59;
        case 0x60: return 0x5B; case 0x61: return 0x5C;
        case 0x62: return 0x52; case 0x63: return 0x41;
        case 0x64: return 0x0A; case 0x65: return 0x6E;
        case 0x67: return 0x51; case 0x68: return 0x69;
        case 0x69: return 0x6B; case 0x6A: return 0x71;
        case 0x6B: return 0x6A; case 0x6C: return 0x40;
        case 0x6D: return 0x4F; case 0x6E: return 0x5A;
        case 0x6F: return 0x62; case 0x70: return 0x37;
        case 0x71: return 0x47; case 0x72: return 0x4F;
        case 0x73: return 0x5C; case 0x74: return 0x4D;
        case 0x75: return 0x5E; case 0x76: return 0x5D;
        default: return 0xFF;
    }
}

static uint32_t macos_keyboard_modifier_mask(const macos_state *st) {
    uint32_t mods = 0;
    if (st->key_down[0xE1] || st->key_down[0xE5]) mods |= shiftKey;
    if (st->key_down[0xE0] || st->key_down[0xE4]) mods |= controlKey;
    if (st->key_down[0xE2] || st->key_down[0xE6]) mods |= optionKey;
    if (st->key_down[0xE3] || st->key_down[0xE7]) mods |= cmdKey;
    if (st->caps_locked) mods |= alphaLock;
    return mods;
}

static void macos_submit_text_scalar(
    macos_state *st, tactus_device_token *token, uint64_t timestamp,
    uint32_t value) {
    if (!st->core || !token) return;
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
        st->core, token, timestamp, 0, codepoint);
}

static void macos_translate_key(
    macos_state *st, macos_hid_device *dev, uint32_t usage,
    uint64_t timestamp) {
    const uint8_t vk = macos_hid_usage_to_vk(usage);
    if (vk == 0xFF || !dev->token) return;
    TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
    if (!source) return;
    CFDataRef data = (CFDataRef)TISGetInputSourceProperty(
        source, kTISPropertyUnicodeKeyLayoutData);
    if (!data || CFGetTypeID(data) != CFDataGetTypeID()) {
        CFRelease(source);
        return;
    }
    const UCKeyboardLayout *layout =
        (const UCKeyboardLayout *)CFDataGetBytePtr(data);
    if (!layout) {
        CFRelease(source);
        return;
    }
    const uint32_t modifiers = macos_keyboard_modifier_mask(st);
    UniChar chars[8];
    UniCharCount length = 0;
    const OSStatus status = UCKeyTranslate(
        layout, (UInt16)vk, kUCKeyActionDown,
        (modifiers >> 8) & 0xFFu, (UInt32)LMGetKbdType(), 0,
        &st->dead_key_state, (UniCharCount)(sizeof(chars) / sizeof(chars[0])),
        &length, chars);
    CFRelease(source);
    if (status != noErr || length == 0) return;
    for (UniCharCount i = 0; i < length; ++i) {
        macos_submit_text_scalar(
            st, dev->token, timestamp, (uint32_t)chars[i]);
    }
}

static void macos_handle_keyboard_element(
    macos_state *st, macos_hid_device *dev, uint32_t usage, int press,
    uint64_t timestamp) {
    if (st->flushing || usage == 0 || usage >= 0x100u) return;
    if (usage >= 0xE0u && usage <= 0xE7u) {
        st->key_down[usage] = press ? 1 : 0;
        return;
    }
    if (usage == 0x39u) {
        if (press && !st->key_down[usage]) {
            st->caps_locked = !st->caps_locked;
        }
        st->key_down[usage] = press ? 1 : 0;
        return;
    }
    if (!press) {
        st->key_down[usage] = 0;
        return;
    }
    st->key_down[usage] = 1;
    macos_translate_key(st, dev, usage, timestamp);
}

static macos_hid_device *macos_register_device_control_lists(
    tactus *core, macos_state *st, IOHIDDeviceRef native) {
    const uint32_t primary_page =
        macos_property_u32(native, CFSTR("PrimaryUsagePage"));
    const uint32_t primary_usage =
        macos_property_u32(native, CFSTR("PrimaryUsage"));
    uint32_t class_flags =
        macos_top_level_class(primary_page, primary_usage);
    if (class_flags == 0) class_flags = TACTUS_DEVICE_CLASS_OTHER;

    macos_hid_device *dev =
        (macos_hid_device *)calloc(1, sizeof(*dev));
    if (!dev) return NULL;
    dev->owner = st;
    dev->native = native;

    CFArrayRef elements = IOHIDDeviceCopyMatchingElements(
        native, NULL, kIOHIDOptionsTypeNone);
    if (!elements) {
        macos_free_hid_device(dev);
        return NULL;
    }
    tactus_control_desc *descs = NULL;
    size_t count = 0;
    size_t capacity = 0;
    int failed = 0;
    const CFIndex n = CFArrayGetCount(elements);
    for (CFIndex i = 0; i < n; ++i) {
        IOHIDElementRef element = (IOHIDElementRef)CFArrayGetValueAtIndex(
            elements, i);
        if (!element) continue;
        macos_scan_contact_element(dev, element);
        if (macos_scan_output_element(dev, element) != 0) {
            failed = 1;
            break;
        }
        const int rc = macos_build_control(
            native, dev, &descs, &count, &capacity,
            element, class_flags);
        if (rc < 0) {
            failed = 1;
            break;
        }
    }
    CFRelease(elements);
    if (failed || count == 0) {
        free(descs);
        macos_free_hid_device(dev);
        return NULL;
    }
    macos_init_contacts(native, dev);
    if (macos_build_element_map(dev) != 0) {
        free(descs);
        macos_free_hid_device(dev);
        return NULL;
    }

    char product[128];
    macos_property_string(native, CFSTR("Product"), product, sizeof(product));
    const char *name = product[0] ? product : "macOS HID Device";
    const uint32_t vendor = macos_property_u32(native, CFSTR("VendorID"));
    const uint32_t product_id =
        macos_property_u32(native, CFSTR("ProductID"));

    tactus_output_desc *out_descs = NULL;
    if (dev->output_count > 0) {
        out_descs = (tactus_output_desc *)calloc(
            dev->output_count, sizeof(*out_descs));
        if (!out_descs) {
            free(descs);
            macos_free_hid_device(dev);
            return NULL;
        }
        for (size_t i = 0; i < dev->output_count; ++i) {
            const macos_output_map *map = &dev->outputs[i];
            out_descs[i].kind = map->kind;
            out_descs[i].flags = 0;
            out_descs[i].usage_page = map->usage_page;
            out_descs[i].usage = map->usage;
            out_descs[i].native_type = map->native_type;
            out_descs[i].native_code = map->native_code;
            out_descs[i].min_value = map->min_value;
            out_descs[i].max_value = map->max_value;
            out_descs[i].report_size = map->report_size;
            out_descs[i].name = map->name;
        }
    }

    if (st->device_count == st->device_capacity) {
        const size_t next = st->device_capacity ? st->device_capacity * 2 : 8;
        macos_hid_device **grown =
            (macos_hid_device **)realloc(
                st->devices, next * sizeof(*grown));
        if (!grown) {
            free(out_descs);
            free(descs);
            macos_free_hid_device(dev);
            return NULL;
        }
        st->devices = grown;
        st->device_capacity = next;
    }

    uint32_t max_contacts = (uint32_t)dev->contact_count;
    if (max_contacts > MACOS_MAX_CONTACTS) max_contacts = MACOS_MAX_CONTACTS;
    const tactus_device_desc desc = {
        .class_flags = class_flags,
        .vendor_id = vendor,
        .product_id = product_id,
        .name = name,
        .controls = descs,
        .control_count = (uint32_t)count,
        .max_contacts = max_contacts,
        .outputs = out_descs,
        .output_count = (uint32_t)dev->output_count,
    };
    dev->token = tactus_core_register_device(core, &desc);
    free(out_descs);
    free(descs);
    if (!dev->token) {
        macos_free_hid_device(dev);
        return NULL;
    }
    st->devices[st->device_count++] = dev;
    return dev;
}

static void macos_input_value_callback(
    void *context, IOReturn result, void *sender, IOHIDValueRef value);

static void macos_device_matched_callback(
    void *context, IOReturn result, void *sender, IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    macos_state *st = (macos_state *)context;
    if (!st || !st->core || !device) return;
    if (macos_find_device(st, device)) return;
    macos_hid_device *dev =
        macos_register_device_control_lists(st->core, st, device);
    if (!dev) return;
    IOHIDDeviceRegisterInputValueCallback(
        device, macos_input_value_callback, dev);
}

static void macos_device_removal_callback(
    void *context, IOReturn result, void *sender, IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    macos_state *st = (macos_state *)context;
    if (!st || !device) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        macos_hid_device *dev = st->devices[i];
        if (!dev || dev->native != device) continue;
        if (st->core && dev->token) {
            tactus_core_unregister_device(st->core, dev->token);
            dev->token = NULL;
        }
        IOHIDDeviceRegisterInputValueCallback(device, NULL, NULL);
        macos_free_hid_device(dev);
        --st->device_count;
        if (i != st->device_count) {
            st->devices[i] = st->devices[st->device_count];
        }
        st->devices[st->device_count] = NULL;
        return;
    }
}

static void macos_input_value_callback(
    void *context, IOReturn result, void *sender, IOHIDValueRef value) {
    (void)result;
    (void)sender;
    macos_hid_device *dev = (macos_hid_device *)context;
    if (!dev || !dev->owner || !dev->owner->core || !value) return;
    macos_state *st = dev->owner;
    IOHIDElementRef element = IOHIDValueGetElement(value);
    if (!element) return;
    const CFIndex raw_value = IOHIDValueGetIntegerValue(value);
    const uint32_t page = IOHIDElementGetUsagePage(element);
    const uint32_t usage = IOHIDElementGetUsage(element);
    const uint64_t timestamp = macos_value_timestamp(st, value);
    if (!st->flushing) {
        if (page == MACOS_HID_PAGE_KEYBOARD) {
            macos_handle_keyboard_element(
                st, dev, usage, raw_value != 0, timestamp);
        }
        macos_handle_contact_element(
            st, dev, element, raw_value, timestamp);
    }

    macos_control_map *control = macos_find_control(dev, element);
    if (!control) return;

    int32_t normalized = 0;
    if (!macos_convert_value(control, raw_value, &normalized)) {
        return;
    }
    if (control->kind == TACTUS_CONTROL_KIND_RELATIVE_AXIS) {
        if (normalized == 0 || st->flushing) return;
    } else {
        if (control->has_last && control->last_value == normalized) {
            return;
        }
        /* Discard stale queued values during capture-entry flush without
         * recording them as the baseline, so the next live value is emitted. */
        if (st->flushing) return;
        control->has_last = 1;
        control->last_value = normalized;
    }

    if (!dev->token) return;
    const tactus_frame_entry entry = {
        .control_id = control->id,
        .value = normalized,
        .flags = 0,
    };
    tactus_core_submit_frame(
        st->core, dev->token, timestamp, 0, &entry, 1);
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

static void macos_free_all_devices(macos_state *st) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i]) {
            if (st->devices[i]->native) {
                IOHIDDeviceRegisterInputValueCallback(
                    st->devices[i]->native, NULL, NULL);
            }
            macos_free_hid_device(st->devices[i]);
        }
    }
    free(st->devices);
    st->devices = NULL;
    st->device_count = 0;
    st->device_capacity = 0;
}

static uint64_t macos_now_ns(const macos_state *st) {
    const uint64_t ticks = mach_absolute_time();
    if (!st || st->timebase_denom == 0 || st->timebase_numer == 0) return 0;
    return (ticks / st->timebase_denom) * st->timebase_numer +
           ((ticks % st->timebase_denom) * st->timebase_numer) /
               st->timebase_denom;
}

static void *macos_objc_id(void *obj, const char *name) {
    if (!obj || !name) return NULL;
    SEL sel = sel_registerName(name);
    return ((void *(*)(void *, SEL))objc_msgSend)(obj, sel);
}

static void *macos_objc_id_ulong(void *obj, const char *name, unsigned long arg) {
    if (!obj || !name) return NULL;
    SEL sel = sel_registerName(name);
    return ((void *(*)(void *, SEL, unsigned long))objc_msgSend)(obj, sel, arg);
}

static unsigned long macos_objc_ulong(void *obj, const char *name) {
    if (!obj || !name) return 0;
    SEL sel = sel_registerName(name);
    return ((unsigned long (*)(void *, SEL))objc_msgSend)(obj, sel);
}

static float macos_objc_float(void *obj, const char *name) {
    if (!obj || !name) return 0.0f;
    SEL sel = sel_registerName(name);
    return ((float (*)(void *, SEL))objc_msgSend)(obj, sel);
}

static int macos_objc_bool(void *obj, const char *name) {
    if (!obj || !name) return 0;
    SEL sel = sel_registerName(name);
    return ((BOOL (*)(void *, SEL))objc_msgSend)(obj, sel) != 0;
}

static void *macos_objc_retain(void *obj) {
    if (!obj) return NULL;
    return ((void *(*)(void *, SEL))objc_msgSend)(
        obj, sel_registerName("retain"));
}

static void macos_objc_release(void *obj) {
    if (!obj) return;
    ((void (*)(void *, SEL))objc_msgSend)(
        obj, sel_registerName("release"));
}

static int macos_gc_button_pressed(void *gamepad, int index) {
    void *button = NULL;
    switch (index) {
        case 0: button = macos_objc_id(gamepad, "buttonA"); break;
        case 1: button = macos_objc_id(gamepad, "buttonB"); break;
        case 2: button = macos_objc_id(gamepad, "buttonX"); break;
        case 3: button = macos_objc_id(gamepad, "buttonY"); break;
        case 4: {
            void *dpad = macos_objc_id(gamepad, "dpad");
            button = macos_objc_id(dpad, "up");
            break;
        }
        case 5: {
            void *dpad = macos_objc_id(gamepad, "dpad");
            button = macos_objc_id(dpad, "down");
            break;
        }
        case 6: {
            void *dpad = macos_objc_id(gamepad, "dpad");
            button = macos_objc_id(dpad, "left");
            break;
        }
        case 7: {
            void *dpad = macos_objc_id(gamepad, "dpad");
            button = macos_objc_id(dpad, "right");
            break;
        }
        case 8: button = macos_objc_id(gamepad, "leftShoulder"); break;
        case 9: button = macos_objc_id(gamepad, "rightShoulder"); break;
        case 10: button = macos_objc_id(gamepad, "buttonMenu"); break;
        case 11: button = macos_objc_id(gamepad, "buttonOptions"); break;
        case 12: button = macos_objc_id(gamepad, "buttonHome"); break;
        case 13: button = macos_objc_id(gamepad, "leftThumbstickButton"); break;
        case 14: button = macos_objc_id(gamepad, "rightThumbstickButton"); break;
        default: break;
    }
    return button ? macos_objc_bool(button, "pressed") : 0;
}

static float macos_gc_axis_value(void *gamepad, int index) {
    switch (index) {
        case 0:
        case 1: {
            void *stick = macos_objc_id(gamepad, "leftThumbstick");
            return macos_objc_float(
                macos_objc_id(stick, index == 0 ? "xAxis" : "yAxis"),
                "value");
        }
        case 2:
        case 3: {
            void *stick = macos_objc_id(gamepad, "rightThumbstick");
            return macos_objc_float(
                macos_objc_id(stick, index == 2 ? "xAxis" : "yAxis"),
                "value");
        }
        case 4:
            return macos_objc_float(
                macos_objc_id(gamepad, "leftTrigger"), "value");
        case 5:
            return macos_objc_float(
                macos_objc_id(gamepad, "rightTrigger"), "value");
        default:
            return 0.0f;
    }
}

static int macos_gc_register(
    macos_state *st, macos_gc_device *dev, void *controller) {
    tactus_control_desc controls[21];
    memset(controls, 0, sizeof(controls));
    static const tactus_control_role button_roles[15] = {
        TACTUS_ROLE_GAMEPAD_SOUTH,
        TACTUS_ROLE_GAMEPAD_EAST,
        TACTUS_ROLE_GAMEPAD_WEST,
        TACTUS_ROLE_GAMEPAD_NORTH,
        TACTUS_ROLE_GAMEPAD_DPAD_UP,
        TACTUS_ROLE_GAMEPAD_DPAD_DOWN,
        TACTUS_ROLE_GAMEPAD_DPAD_LEFT,
        TACTUS_ROLE_GAMEPAD_DPAD_RIGHT,
        TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER,
        TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER,
        TACTUS_ROLE_GAMEPAD_START,
        TACTUS_ROLE_GAMEPAD_SELECT,
        TACTUS_ROLE_GAMEPAD_HOME,
        TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON,
        TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON,
    };
    static const tactus_control_role axis_roles[6] = {
        TACTUS_ROLE_GAMEPAD_LEFT_STICK_X,
        TACTUS_ROLE_GAMEPAD_LEFT_STICK_Y,
        TACTUS_ROLE_GAMEPAD_RIGHT_STICK_X,
        TACTUS_ROLE_GAMEPAD_RIGHT_STICK_Y,
        TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER,
        TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER,
    };
    for (int i = 0; i < 15; ++i) {
        tactus_control_desc *desc = &controls[i];
        desc->kind = TACTUS_CONTROL_KIND_BUTTON;
        desc->role = button_roles[i];
        desc->native_type = MACOS_NATIVE_GAMECONTROLLER;
        desc->native_code = (uint32_t)i + 1u;
        desc->min_value = 0;
        desc->max_value = 1;
        desc->neutral_value = 0;
        desc->initial_value = 0;
        desc->name = "GameController Button";
    }
    for (int i = 0; i < 6; ++i) {
        tactus_control_desc *desc = &controls[15 + i];
        desc->kind = TACTUS_CONTROL_KIND_ABSOLUTE_AXIS;
        desc->role = axis_roles[i];
        desc->flags = i < 4 ? TACTUS_CONTROL_FLAG_BIPOLAR : 0;
        desc->native_type = MACOS_NATIVE_GAMECONTROLLER;
        desc->native_code = (uint32_t)(15 + i) + 1u;
        desc->min_value = i < 4 ? -TACTUS_AXIS_FULL_SCALE : 0;
        desc->max_value = TACTUS_AXIS_FULL_SCALE;
        desc->neutral_value = 0;
        desc->initial_value = 0;
        desc->name = "GameController Axis";
    }
    const tactus_device_desc desc = {
        .class_flags = TACTUS_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 0,
        .product_id = 0,
        .bus = 0,
        .name = "GameController Gamepad",
        .controls = controls,
        .control_count = 21,
        .max_contacts = 0,
        .outputs = NULL,
        .output_count = 0,
    };
    tactus_device_token *token = tactus_core_register_device(st->core, &desc);
    if (!token) return -1;
    memset(dev, 0, sizeof(*dev));
    dev->controller = macos_objc_retain(controller);
    dev->token = token;
    for (int i = 0; i < 15; ++i) dev->button_ids[i] = (uint32_t)i + 1u;
    for (int i = 0; i < 6; ++i) dev->axis_ids[i] = (uint32_t)(15 + i) + 1u;
    return 0;
}

static void macos_gc_sync(macos_state *st) {
    if (!st || !st->core || !st->gc_available) return;
    void *pool_class = objc_getClass("NSAutoreleasePool");
    void *pool = pool_class
        ? macos_objc_id(macos_objc_id(pool_class, "alloc"), "init") : NULL;
    Class controller_class = objc_getClass("GCController");
    void *controllers = controller_class
        ? macos_objc_id((void *)controller_class, "controllers") : NULL;
    if (controllers) controllers = macos_objc_retain(controllers);
    unsigned long count = controllers
        ? macos_objc_ulong(controllers, "count") : 0;
    if (count > 16) count = 16;
    void *current[16];
    for (unsigned long i = 0; i < count; ++i) {
        current[i] = macos_objc_id_ulong(controllers, "objectAtIndex:", i);
    }

    for (size_t i = 0; i < st->gc_device_count;) {
        macos_gc_device *dev = &st->gc_devices[i];
        int present = 0;
        for (unsigned long j = 0; j < count; ++j) {
            if (current[j] == dev->controller) {
                present = 1;
                break;
            }
        }
        if (present) {
            ++i;
            continue;
        }
        if (dev->token) {
            tactus_core_unregister_device(st->core, dev->token);
            dev->token = NULL;
        }
        macos_objc_release(dev->controller);
        if (i + 1 < st->gc_device_count) {
            memmove(
                &st->gc_devices[i], &st->gc_devices[i + 1],
                (st->gc_device_count - i - 1) * sizeof(st->gc_devices[0]));
        }
        --st->gc_device_count;
        memset(&st->gc_devices[st->gc_device_count], 0,
               sizeof(st->gc_devices[0]));
    }

    for (unsigned long j = 0; j < count; ++j) {
        if (!current[j]) continue;
        if (!macos_objc_id(current[j], "extendedGamepad")) continue;
        int known = 0;
        for (size_t i = 0; i < st->gc_device_count; ++i) {
            if (st->gc_devices[i].controller == current[j]) {
                known = 1;
                break;
            }
        }
        if (known || st->gc_device_count >= 8) continue;
        macos_gc_device *dev = &st->gc_devices[st->gc_device_count];
        if (macos_gc_register(st, dev, current[j]) == 0) {
            ++st->gc_device_count;
        }
    }

    const uint64_t timestamp = macos_now_ns(st);
    for (size_t i = 0; i < st->gc_device_count; ++i) {
        macos_gc_device *dev = &st->gc_devices[i];
        if (!dev->token) continue;
        void *gamepad = macos_objc_id(dev->controller, "extendedGamepad");
        if (!gamepad) continue;
        tactus_frame_entry entries[21];
        size_t entry_count = 0;
        const int initial = !dev->has_state;
        for (int b = 0; b < 15; ++b) {
            const int pressed = macos_gc_button_pressed(gamepad, b) ? 1 : 0;
            const float last = dev->last_buttons[b];
            if (initial ? pressed != 0 : (float)pressed != last) {
                entries[entry_count].control_id = dev->button_ids[b];
                entries[entry_count].value = pressed;
                entries[entry_count].flags = 0;
                ++entry_count;
            }
            dev->last_buttons[b] = (float)pressed;
        }
        for (int a = 0; a < 6; ++a) {
            const float raw = macos_gc_axis_value(gamepad, a);
            int32_t value = 0;
            if (a < 4) {
                const float scaled = raw * (float)TACTUS_AXIS_FULL_SCALE;
                if (scaled >= (float)TACTUS_AXIS_FULL_SCALE) {
                    value = TACTUS_AXIS_FULL_SCALE;
                } else if (scaled <= -(float)TACTUS_AXIS_FULL_SCALE) {
                    value = -TACTUS_AXIS_FULL_SCALE;
                } else {
                    value = (int32_t)(scaled >= 0.0f
                        ? scaled + 0.5f : scaled - 0.5f);
                }
            } else {
                const float scaled = raw * (float)TACTUS_AXIS_FULL_SCALE;
                if (scaled <= 0.0f) value = 0;
                else if (scaled >= (float)TACTUS_AXIS_FULL_SCALE) {
                    value = TACTUS_AXIS_FULL_SCALE;
                } else {
                    value = (int32_t)(scaled + 0.5f);
                }
            }
            if (initial ? value != 0 : (float)value != dev->last_axes[a]) {
                entries[entry_count].control_id = dev->axis_ids[a];
                entries[entry_count].value = value;
                entries[entry_count].flags = 0;
                ++entry_count;
            }
            dev->last_axes[a] = (float)value;
        }
        dev->has_state = 1;
        if (entry_count > 0) {
            (void)tactus_core_submit_frame(
                st->core, dev->token, timestamp, 0, entries, entry_count);
        }
    }
    if (controllers) macos_objc_release(controllers);
    if (pool) {
        ((void (*)(void *, SEL))objc_msgSend)(
            pool, sel_registerName("drain"));
    }
}

static void macos_gc_init(macos_state *st) {
    if (!st) return;
    st->gc_available = objc_getClass("GCController") != NULL;
    st->gc_device_count = 0;
    memset(st->gc_devices, 0, sizeof(st->gc_devices));
}

static void macos_gc_shutdown(macos_state *st) {
    if (!st) return;
    for (size_t i = 0; i < st->gc_device_count; ++i) {
        if (st->gc_devices[i].token && st->core) {
            tactus_core_unregister_device(st->core, st->gc_devices[i].token);
            st->gc_devices[i].token = NULL;
        }
        macos_objc_release(st->gc_devices[i].controller);
        st->gc_devices[i].controller = NULL;
    }
    st->gc_device_count = 0;
}

static int macos_start(tactus *core, char *err, size_t err_cap) {
#if defined(TACTUS_MACOS_ACCESS_API)
    if (__builtin_available(macOS 10.15, *)) {
        IOHIDAccessType access =
            IOHIDCheckAccess(kIOHIDRequestTypeListenEvent);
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
    }
#endif

    macos_state *st = (macos_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "macOS: state allocation failed");
        return -1;
    }
    st->core = core;
    macos_gc_init(st);
    atomic_init(&st->wake_pending, 0);
    mach_timebase_info_data_t timebase;
    memset(&timebase, 0, sizeof(timebase));
    if (mach_timebase_info(&timebase) == KERN_SUCCESS) {
        st->timebase_numer = (uint64_t)timebase.numer;
        st->timebase_denom = (uint64_t)timebase.denom;
    }
    st->run_loop = CFRunLoopGetCurrent();
    CFRetain(st->run_loop);

    st->manager = IOHIDManagerCreate(
        kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!st->manager) {
        snprintf(err, err_cap, "macOS: IOHIDManagerCreate failed");
        goto fail;
    }

    CFMutableArrayRef matches = CFArrayCreateMutable(
        kCFAllocatorDefault, 16, &kCFTypeArrayCallBacks);
    if (!matches) {
        snprintf(err, err_cap, "macOS: matching array allocation failed");
        goto fail;
    }
    static const uint32_t usages[][2] = {
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_POINTER },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_MOUSE },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_JOYSTICK },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_GAMEPAD },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_KEYBOARD },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_KEYPAD },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_MULTIAXIS },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_SYSTEM_CONTROL },
        { MACOS_HID_PAGE_CONSUMER, MACOS_HID_USAGE_CONSUMER_CONTROL },
        { MACOS_HID_PAGE_DIGITIZER, MACOS_HID_USAGE_DIGITIZER },
        { MACOS_HID_PAGE_DIGITIZER, MACOS_HID_USAGE_DIGITIZER_PEN },
        { MACOS_HID_PAGE_DIGITIZER, MACOS_HID_USAGE_DIGITIZER_TOUCH_SCREEN },
        { MACOS_HID_PAGE_DIGITIZER, MACOS_HID_USAGE_DIGITIZER_TOUCH_PAD },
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

    IOHIDManagerRegisterDeviceMatchingCallback(
        st->manager, macos_device_matched_callback, st);
    IOHIDManagerRegisterDeviceRemovalCallback(
        st->manager, macos_device_removal_callback, st);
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
    /* Process already-connected devices before the first wait iteration. */
    (void)CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, false);
    macos_gc_sync(st);
    return 0;

fail:
    if (st->manager) {
        IOHIDManagerRegisterDeviceMatchingCallback(st->manager, NULL, NULL);
        IOHIDManagerRegisterDeviceRemovalCallback(st->manager, NULL, NULL);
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
    macos_free_all_devices(st);
    free(st);
    return -1;
}

static void macos_stop(tactus *core) {
    macos_state *st = (macos_state *)core->backend;
    if (!st) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i] && st->devices[i]->native) {
            IOHIDDeviceRegisterInputValueCallback(
                st->devices[i]->native, NULL, NULL);
        }
    }
    if (st->manager) {
        IOHIDManagerRegisterDeviceMatchingCallback(st->manager, NULL, NULL);
        IOHIDManagerRegisterDeviceRemovalCallback(st->manager, NULL, NULL);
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
    macos_gc_shutdown(st);
    macos_free_all_devices(st);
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
    if (!st || !st->run_loop) return;
    st->flushing = 1;
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, false);
    st->flushing = 0;
    memset(st->key_down, 0, sizeof(st->key_down));
    st->caps_locked = 0;
    st->dead_key_state = 0;
    st->pending_high_surrogate = 0;
    for (size_t i = 0; i < st->device_count; ++i) {
        macos_hid_device *dev = st->devices[i];
        if (!dev) continue;
        for (size_t j = 0; j < dev->contact_count; ++j) {
            dev->contacts[j].active = 0;
        }
    }
    for (size_t i = 0; i < st->gc_device_count; ++i) {
        st->gc_devices[i].has_state = 0;
        memset(st->gc_devices[i].last_buttons, 0,
               sizeof(st->gc_devices[i].last_buttons));
        memset(st->gc_devices[i].last_axes, 0,
               sizeof(st->gc_devices[i].last_axes));
    }
    (void)atomic_exchange_explicit(
        &st->wake_pending, 0, memory_order_acq_rel);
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
        if (st->gc_available) macos_gc_sync(st);
        CFRunLoopRunInMode(
            kCFRunLoopDefaultMode,
            st->gc_available ? MACOS_GAMECONTROLLER_POLL_INTERVAL : DBL_MAX,
            false);
    }
}

static macos_hid_device *macos_find_hid_by_device_id(
    macos_state *st, uint32_t device_id) {
    if (!st) return NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        macos_hid_device *dev = st->devices[i];
        if (dev && dev->token &&
            tactus_core_device_id(dev->token) == device_id) {
            return dev;
        }
    }
    return NULL;
}

static int macos_output_scalar(
    tactus *core, uint32_t device_id, uint32_t output_id, int32_t value) {
    macos_state *st = core ? (macos_state *)core->backend : NULL;
    macos_hid_device *dev = macos_find_hid_by_device_id(st, device_id);
    if (!dev || output_id == 0 || output_id > dev->output_count) return -1;
    const macos_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACTUS_OUTPUT_KIND_LED || !output->element) return -1;
    if (value < output->min_value) value = output->min_value;
    if (value > output->max_value) value = output->max_value;
    IOHIDValueRef value_ref = IOHIDValueCreateWithIntegerValue(
        kCFAllocatorDefault, output->element, mach_absolute_time(),
        (CFIndex)value);
    if (!value_ref) return -1;
    const IOReturn result =
        IOHIDDeviceSetValue(dev->native, output->element, value_ref);
    CFRelease(value_ref);
    return result == kIOReturnSuccess ? 0 : -1;
}

static int macos_output_report(
    tactus *core, uint32_t device_id, uint32_t output_id,
    const uint8_t *data, size_t size) {
    macos_state *st = core ? (macos_state *)core->backend : NULL;
    macos_hid_device *dev = macos_find_hid_by_device_id(st, device_id);
    if (!dev || !data || size == 0 ||
        output_id == 0 || output_id > dev->output_count) {
        return -1;
    }
    const macos_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACTUS_OUTPUT_KIND_OUTPUT_REPORT &&
        output->kind != TACTUS_OUTPUT_KIND_FEATURE_REPORT) {
        return -1;
    }
    if (output->report_size != 0 && size != output->report_size) return -1;
    const IOHIDReportType report_type =
        output->kind == TACTUS_OUTPUT_KIND_OUTPUT_REPORT
            ? kIOHIDReportTypeOutput : kIOHIDReportTypeFeature;
    const IOReturn result = IOHIDDeviceSetReport(
        dev->native, report_type, (CFIndex)output->report_id,
        data, (CFIndex)size);
    return result == kIOReturnSuccess ? 0 : -1;
}

const tactus_backend_ops tactus_macos_ops = {
    .name = "macos-iohid",
    .flags = TACTUS_CAP_HOTPLUG | TACTUS_CAP_CONTACTS |
        TACTUS_CAP_TEXT | TACTUS_CAP_OUTPUT,
    .start = macos_start,
    .stop = macos_stop,
    .wake = macos_wake,
    .flush = macos_flush,
    .wait = macos_wait,
    .output_scalar = macos_output_scalar,
    .output_report = macos_output_report,
};