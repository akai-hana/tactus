/* SPDX-License-Identifier: MPL-2.0 */
/*
 * macOS IOHIDManager raw input backend.
 *
 * Runs on the input thread: creates an IOHIDManager matched to Generic Desktop
 * pointer/mouse/joystick/gamepad/keyboard/keypad/multiaxis/system-control,
 * Consumer Control, and generic/pen Digitizer collections, schedules it on the
 * thread's CFRunLoop, enumerates input elements, and submits generic
 * control/axis frames from IOHID value callbacks. Device matching/removal
 * callbacks maintain hotplug state.
 * Keyboard controls use physical USB HID usages without active layout
 * translation. A CFRunLoopSource wakes the loop for capture changes and
 * shutdown. Focus/capture gating and synthetic neutralization belong to the
 * core.
 */
#include "tactus_internal.h"

#include <Availability.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDElement.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <IOKit/hid/IOHIDValue.h>
#include <mach/mach_time.h>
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
#define MACOS_HID_USAGE_DIGITIZER_TIP_SWITCH 0x42u

enum {
    MACOS_NATIVE_HID = 1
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

typedef struct macos_hid_device {
    struct macos_state *owner;
    IOHIDDeviceRef native;
    tactus_device_token *token;
    macos_control_map *controls;
    size_t control_count;
    size_t control_capacity;
    macos_element_slot *element_map;
    size_t element_map_capacity;
} macos_hid_device;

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
         usage == MACOS_HID_USAGE_DIGITIZER_PEN)) {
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
    free(dev->controls);
    free(dev->element_map);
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

    if (st->device_count == st->device_capacity) {
        const size_t next = st->device_capacity ? st->device_capacity * 2 : 8;
        macos_hid_device **grown =
            (macos_hid_device **)realloc(
                st->devices, next * sizeof(*grown));
        if (!grown) {
            free(descs);
            macos_free_hid_device(dev);
            return NULL;
        }
        st->devices = grown;
        st->device_capacity = next;
    }

    const tactus_device_desc desc = {
        .class_flags = class_flags,
        .vendor_id = vendor,
        .product_id = product_id,
        .name = name,
        .controls = descs,
        .control_count = (uint32_t)count,
    };
    dev->token = tactus_core_register_device(core, &desc);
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

    macos_control_map *control = macos_find_control(dev, element);
    if (!control) return;

    int32_t normalized = 0;
    if (!macos_convert_value(
            control, IOHIDValueGetIntegerValue(value), &normalized)) {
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
        st->core, dev->token,
        macos_value_timestamp(st, value), 0, &entry, 1);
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
        kCFAllocatorDefault, 12, &kCFTypeArrayCallBacks);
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
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, DBL_MAX, false);
    }
}

const tactus_backend_ops tactus_macos_ops = {
    .name = "macos-iohid",
    .flags = TACTUS_CAP_HOTPLUG,
    .start = macos_start,
    .stop = macos_stop,
    .wake = macos_wake,
    .flush = macos_flush,
    .wait = macos_wait,
};