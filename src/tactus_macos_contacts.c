/* SPDX-License-Identifier: MPL-2.0 */
/* macOS HID digitizer contact tracking and event emission. */
#include "tactus_macos_internal.h"


IOHIDElementRef macos_contact_collection(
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

macos_contact_slot *macos_contact_slot_for(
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
        ? TACT_CONTACT_TOOL_FINGER : TACT_CONTACT_TOOL_PEN;
    return slot;
}

void macos_scan_contact_element(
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

int macos_read_element_raw(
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

int macos_normalize_contact_axis(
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
                -TACT_AXIS_FULL_SCALE, TACT_AXIS_FULL_SCALE, out);
        }
        int32_t unsigned_value = 0;
        if (!tactus_normalize_axis(
                (int64_t)raw, lmin, lmax, 0,
                TACT_AXIS_FULL_SCALE, &unsigned_value)) {
            return 0;
        }
        *out = unsigned_value * 2 - TACT_AXIS_FULL_SCALE;
        return 1;
    }
    return tactus_normalize_axis(
        (int64_t)raw, lmin, lmax, 0, TACT_AXIS_FULL_SCALE, out);
}

void macos_init_contacts(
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

uint32_t macos_contact_id(const macos_contact_slot *slot, size_t index) {
    if (slot->has_native_id && slot->native_id != UINT32_MAX) {
        return slot->native_id + 1u;
    }
    return (uint32_t)index + 1u;
}

void macos_emit_contact(
    macos_state *st, macos_hid_device *dev, size_t index,
    const macos_contact_slot *slot, tact_contact_phase phase,
    uint32_t contact_id, uint64_t timestamp) {
    if (!dev->token || !st->host) return;
    const tact_contact_event event = {
        .contact_id = contact_id,
        .phase = phase,
        .tool = slot->eraser_value
            ? TACT_CONTACT_TOOL_ERASER : slot->tool,
        .x = slot->x_value,
        .y = slot->y_value,
        .pressure = slot->pressure_value,
        .tilt_x = slot->tilt_x_value,
        .tilt_y = slot->tilt_y_value,
    };
    (void)index;
    const tactus_submit_time time = macos_hid_time(st, timestamp);
    tactus_backend_submit_contact_timed(
        st->host, dev->token, &time, 0, &event);
}

void macos_handle_contact_element(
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
                    st, dev, index, slot, TACT_CONTACT_PHASE_CANCEL,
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
            st, dev, index, slot, TACT_CONTACT_PHASE_BEGIN,
            contact_id, timestamp);
    } else if (present && slot->active) {
        macos_emit_contact(
            st, dev, index, slot, TACT_CONTACT_PHASE_UPDATE,
            contact_id, timestamp);
    } else if (!present && slot->active) {
        slot->active = 0;
        macos_emit_contact(
            st, dev, index, slot, TACT_CONTACT_PHASE_END,
            contact_id, timestamp);
    }
}
