/* SPDX-License-Identifier: MPL-2.0 */
/* macOS IOHIDManager device discovery, control mapping, and callbacks. */
#include "tactus_macos_internal.h"

int32_t macos_clamp_i32(int64_t value) {
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int32_t)value;
}

tact_control_role tactus_macos_hid_button_to_role(unsigned usage) {
    return tactus_hid_pointer_button_to_role(usage);
}

tact_control_role tactus_macos_hid_usage_to_role(uint32_t usage) {
    return tactus_hid_keyboard_usage_to_role(usage);
}

tact_control_role macos_element_role(
    uint32_t class_flags, uint32_t page, uint32_t usage, int axis) {
    return tactus_hid_control_role(class_flags, page, usage, axis);
}

uint32_t macos_top_level_class(uint32_t page, uint32_t usage) {
    return tactus_hid_device_class(page, usage);
}

uint32_t macos_property_u32(IOHIDDeviceRef device, CFStringRef key) {
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID()) return 0;
    int32_t number = 0;
    if (!CFNumberGetValue((CFNumberRef)value, kCFNumberSInt32Type, &number)) {
        return 0;
    }
    return (uint32_t)number;
}

void macos_property_string(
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

uint64_t macos_value_timestamp(
    const macos_state *st, IOHIDValueRef value) {
    const uint64_t ticks = (uint64_t)IOHIDValueGetTimeStamp(value);
    if (ticks == 0 || !st || st->timebase_denom == 0 ||
        st->timebase_numer == 0) {
        return 0;
    }
    uint64_t ns = 0;
    if (!tactus_timestamp_from_ticks(
            ticks, st->timebase_numer, st->timebase_denom, &ns)) {
        return 0;
    }
    return ns;
}

uint32_t macos_timestamp_resolution(const macos_state *st) {
    if (!st || st->timebase_denom == 0 || st->timebase_numer == 0) return 1;
    const uint64_t r = st->timebase_numer / st->timebase_denom;
    if (r == 0) return 1;
    return r > UINT32_MAX ? UINT32_MAX : (uint32_t)r;
}

tactus_submit_time macos_hid_time(
    const macos_state *st, uint64_t timestamp_ns) {
    tactus_submit_time time;
    memset(&time, 0, sizeof(time));
    time.receipt_ns = tactus_backend_now_ns(st->host);
    if (timestamp_ns != 0) {
        time.event_ns = timestamp_ns;
        time.source = TACT_TIMESTAMP_KERNEL;
        time.resolution_ns = macos_timestamp_resolution(st);
    } else {
        time.event_ns = time.receipt_ns;
        time.source = TACT_TIMESTAMP_RECEIPT;
        time.resolution_ns = 0;
    }
    return time;
}

int macos_convert_value(
    const macos_control_map *control, CFIndex raw, int32_t *out) {
    if (!out) return 0;
    switch (control->kind) {
        case TACT_CONTROL_KIND_BUTTON:
            *out = raw != 0 ? 1 : 0;
            return 1;
        case TACT_CONTROL_KIND_SWITCH:
            *out = raw != 0 ? 1 : 0;
            return 1;
        case TACT_CONTROL_KIND_HAT:
            if (raw >= 0 && raw <= 7) {
                *out = (int32_t)raw + 1;
            } else {
                *out = control->target_min > 0 ? control->target_min : 0;
            }
            return 1;
        case TACT_CONTROL_KIND_RELATIVE_AXIS: {
            int64_t value = (int64_t)raw;
            if (control->scale_120) value *= 120;
            *out = macos_clamp_i32(value);
            return 1;
        }
        case TACT_CONTROL_KIND_ABSOLUTE_AXIS:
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

void macos_free_hid_device(macos_hid_device *dev) {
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

size_t macos_element_hash(IOHIDElementRef element) {
    uintptr_t bits = (uintptr_t)element;
    bits ^= bits >> 33;
    bits *= (uintptr_t)0xff51afd7ed558ccdULL;
    bits ^= bits >> 33;
    return (size_t)bits;
}

int macos_build_element_map(macos_hid_device *dev) {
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

macos_control_map *macos_find_control(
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

macos_hid_device *macos_find_device(
    macos_state *st, IOHIDDeviceRef native) {
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i] && st->devices[i]->native == native) {
            return st->devices[i];
        }
    }
    return NULL;
}

int macos_add_control(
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
    copy.flags &= ~(uint32_t)TACT_CONTROL_FLAG_VALUE_VALID;
    (*descs)[*count] = copy;
    macos_control_map map_copy = *map;
    map_copy.id = (uint32_t)(*count) + 1;
    dev->controls[*count] = map_copy;
    ++*count;
    dev->control_count = *count;
    return 0;
}

const char *macos_control_name(
    uint32_t class_flags, uint32_t page, tact_control_kind kind) {
    if (page == MACOS_HID_PAGE_KEYBOARD) return "macOS Keyboard Key";
    if (page == MACOS_HID_PAGE_CONSUMER) return "macOS Media Control";
    if (page == MACOS_HID_PAGE_DIGITIZER) return "macOS Digitizer Control";
    if (kind == TACT_CONTROL_KIND_HAT) return "macOS HID Hat";
    if (kind == TACT_CONTROL_KIND_RELATIVE_AXIS) {
        return "macOS HID Relative Axis";
    }
    if (kind == TACT_CONTROL_KIND_ABSOLUTE_AXIS) {
        return "macOS HID Absolute Axis";
    }
    if ((class_flags & TACT_DEVICE_CLASS_POINTER) != 0) {
        return "macOS Pointer Button";
    }
    if ((class_flags & TACT_DEVICE_CLASS_GAMEPAD) != 0) {
        return "macOS Gamepad Button";
    }
    return "macOS HID Button";
}

int macos_build_control(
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

    tact_control_kind kind = TACT_CONTROL_KIND_BUTTON;
    tact_control_role role = TACT_ROLE_NONE;
    int32_t target_min = 0;
    int32_t target_max = 1;
    int32_t neutral = 0;
    int scale_120 = 0;
    uint32_t flags = 0;
    const char *unit = NULL;
    if (page == MACOS_HID_PAGE_GENERIC_DESKTOP &&
        usage == MACOS_HID_USAGE_GD_HAT_SWITCH) {
        kind = TACT_CONTROL_KIND_HAT;
        target_min = 0;
        target_max = 8;
        neutral = 0;
    } else if (page == MACOS_HID_PAGE_CONSUMER &&
               usage == MACOS_HID_USAGE_CONSUMER_AC_PAN) {
        kind = TACT_CONTROL_KIND_RELATIVE_AXIS;
        role = TACT_ROLE_WHEEL_X;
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
        kind = TACT_CONTROL_KIND_BUTTON;
        target_min = 0;
        target_max = 1;
        neutral = 0;
        role = macos_element_role(class_flags, page, usage, 0);
    } else if (type == kIOHIDElementTypeInput_Axis ||
               type == kIOHIDElementTypeInput_Misc) {
        const int relative = IOHIDElementIsRelative(element) != 0;
        role = macos_element_role(class_flags, page, usage, 1);
        if (relative) {
            kind = TACT_CONTROL_KIND_RELATIVE_AXIS;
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
            kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS;
            const int bipolar = logical_min < 0 && logical_max > 0;
            target_min = bipolar ? -TACT_AXIS_FULL_SCALE : 0;
            target_max = TACT_AXIS_FULL_SCALE;
            neutral = 0;
            unit = "normalized";
            flags = bipolar ? TACT_CONTROL_FLAG_BIPOLAR : 0;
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

    if (kind != TACT_CONTROL_KIND_RELATIVE_AXIS) {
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

macos_hid_device *macos_register_device_control_lists(
    const tact_host *host, macos_state *st, IOHIDDeviceRef native) {
    const uint32_t primary_page =
        macos_property_u32(native, CFSTR("PrimaryUsagePage"));
    const uint32_t primary_usage =
        macos_property_u32(native, CFSTR("PrimaryUsage"));
    uint32_t class_flags =
        macos_top_level_class(primary_page, primary_usage);
    if (class_flags == 0) class_flags = TACT_DEVICE_CLASS_OTHER;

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
    dev->token = tactus_backend_register_device(host, &desc);
    free(out_descs);
    free(descs);
    if (!dev->token) {
        macos_free_hid_device(dev);
        return NULL;
    }
    st->devices[st->device_count++] = dev;
    return dev;
}

void macos_device_matched_callback(
    void *context, IOReturn result, void *sender, IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    macos_state *st = (macos_state *)context;
    if (!st || !st->host || !device) return;
    if (macos_find_device(st, device)) return;
    macos_hid_device *dev =
        macos_register_device_control_lists(st->host, st, device);
    if (!dev) return;
    IOHIDDeviceRegisterInputValueCallback(
        device, macos_input_value_callback, dev);
}

void macos_device_removal_callback(
    void *context, IOReturn result, void *sender, IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    macos_state *st = (macos_state *)context;
    if (!st || !device) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        macos_hid_device *dev = st->devices[i];
        if (!dev || dev->native != device) continue;
        if (st->host && dev->token) {
            tactus_backend_unregister_device(st->host, dev->token);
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

void macos_input_value_callback(
    void *context, IOReturn result, void *sender, IOHIDValueRef value) {
    (void)result;
    (void)sender;
    macos_hid_device *dev = (macos_hid_device *)context;
    if (!dev || !dev->owner || !dev->owner->host || !value) return;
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
    if (control->kind == TACT_CONTROL_KIND_RELATIVE_AXIS) {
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
    const tactus_submit_time time = macos_hid_time(st, timestamp);
    tactus_backend_submit_frame_timed(
        st->host, dev->token, &time, 0, &entry, 1);
}

void macos_wake_perform(void *info) {
    macos_state *st = (macos_state *)info;
    if (!st) return;
    atomic_store_explicit(&st->wake_pending, 1, memory_order_release);
    if (st->run_loop) CFRunLoopStop(st->run_loop);
}

CFDictionaryRef macos_matching_dictionary(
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

void macos_free_all_devices(macos_state *st) {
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
