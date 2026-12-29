/* SPDX-License-Identifier: MPL-2.0 */
/* macOS HID output and feature report handling. */
#include "tactus_macos_internal.h"


int macos_add_output(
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

int macos_scan_output_element(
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
        map.kind = TACT_OUTPUT_KIND_LED;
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
    const tact_output_kind report_kind = is_output
        ? TACT_OUTPUT_KIND_OUTPUT_REPORT : TACT_OUTPUT_KIND_FEATURE_REPORT;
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

macos_hid_device *macos_find_hid_by_device_id(
    macos_state *st, uint32_t device_id) {
    if (!st) return NULL;
    for (size_t i = 0; i < st->device_count; ++i) {
        macos_hid_device *dev = st->devices[i];
        if (dev && dev->token &&
            tactus_backend_device_id(st->host, dev->token) == device_id) {
            return dev;
        }
    }
    return NULL;
}

int macos_output_scalar(
    void *state, uint32_t device_id, uint32_t output_id, int32_t value) {
    macos_state *st = (macos_state *)state;
    macos_hid_device *dev = macos_find_hid_by_device_id(st, device_id);
    if (!dev || output_id == 0 || output_id > dev->output_count) return -1;
    const macos_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACT_OUTPUT_KIND_LED || !output->element) return -1;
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

int macos_output_report(
    void *state, uint32_t device_id, uint32_t output_id,
    const uint8_t *data, size_t size) {
    macos_state *st = (macos_state *)state;
    macos_hid_device *dev = macos_find_hid_by_device_id(st, device_id);
    if (!dev || !data || size == 0 ||
        output_id == 0 || output_id > dev->output_count) {
        return -1;
    }
    const macos_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACT_OUTPUT_KIND_OUTPUT_REPORT &&
        output->kind != TACT_OUTPUT_KIND_FEATURE_REPORT) {
        return -1;
    }
    if (output->report_size != 0 && size != output->report_size) return -1;
    const IOHIDReportType report_type =
        output->kind == TACT_OUTPUT_KIND_OUTPUT_REPORT
            ? kIOHIDReportTypeOutput : kIOHIDReportTypeFeature;
    const IOReturn result = IOHIDDeviceSetReport(
        dev->native, report_type, (CFIndex)output->report_id,
        data, (CFIndex)size);
    return result == kIOReturnSuccess ? 0 : -1;
}
