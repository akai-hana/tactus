/* SPDX-License-Identifier: MPL-2.0 */
/* Windows HID output report and LED handling. */
#include "tactus_win32_internal.h"


int win32_find_hid_by_device_id(
    win32_state *st, uint32_t device_id, win32_hid_device **out_device) {
    if (!st || device_id == 0) return -1;
    for (size_t i = 0; i < st->hid_count; ++i) {
        win32_hid_device *device = &st->hid_devices[i];
        if (device->token &&
            tactus_backend_device_id(st->host, device->token) == device_id) {
            if (out_device) *out_device = device;
            return 0;
        }
    }
    return -1;
}

int win32_output_scalar(
    void *state, uint32_t device_id, uint32_t output_id, int32_t value) {
    win32_state *st = (win32_state *)state;
    win32_hid_device *dev = NULL;
    if (win32_find_hid_by_device_id(st, device_id, &dev) != 0) return -1;
    if (!dev->file || dev->file == INVALID_HANDLE_VALUE ||
        !dev->file_writable) {
        return -1;
    }
    if (output_id == 0 || output_id > dev->output_count) return -1;
    win32_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACT_OUTPUT_KIND_LED) return -1;
    if (output->native_type != WIN32_NATIVE_HID_OUTPUT_LED &&
        output->native_type != WIN32_NATIVE_HID_FEATURE_LED) {
        return -1;
    }
    if (output->report_size == 0) return -1;
    BYTE *buffer = (BYTE *)calloc(output->report_size, 1);
    if (!buffer) return -1;
    if (output->report_id != 0) buffer[0] = output->report_id;
    const HIDP_REPORT_TYPE type =
        output->native_type == WIN32_NATIVE_HID_FEATURE_LED
            ? HidP_Feature : HidP_Output;
    const ULONG usage_value = value != 0 ? 1u : 0u;
    const NTSTATUS status = HidP_SetUsageValue(
        type, output->usage_page, output->link_collection, output->usage,
        usage_value, dev->preparsed, (PCHAR)buffer,
        (ULONG)output->report_size);
    int result = -1;
    if (status == HIDP_STATUS_SUCCESS) {
        const BOOLEAN ok = output->native_type == WIN32_NATIVE_HID_FEATURE_LED
            ? HidD_SetFeature(dev->file, buffer, (ULONG)output->report_size)
            : HidD_SetOutputReport(dev->file, buffer,
                                   (ULONG)output->report_size);
        if (ok) result = 0;
    }
    free(buffer);
    return result;
}

int win32_output_report(
    void *state, uint32_t device_id, uint32_t output_id,
    const uint8_t *data, size_t size) {
    win32_state *st = (win32_state *)state;
    win32_hid_device *dev = NULL;
    if (win32_find_hid_by_device_id(st, device_id, &dev) != 0) return -1;
    if (!dev->file || dev->file == INVALID_HANDLE_VALUE ||
        !dev->file_writable) {
        return -1;
    }
    if (output_id == 0 || output_id > dev->output_count) return -1;
    win32_output_map *output = &dev->outputs[output_id - 1u];
    if (output->kind != TACT_OUTPUT_KIND_OUTPUT_REPORT &&
        output->kind != TACT_OUTPUT_KIND_FEATURE_REPORT) {
        return -1;
    }
    if (!data || size == 0 || size != output->report_size) return -1;
    const BOOLEAN ok = output->kind == TACT_OUTPUT_KIND_FEATURE_REPORT
        ? HidD_SetFeature(dev->file, (PVOID)data, (ULONG)size)
        : HidD_SetOutputReport(dev->file, (PVOID)data, (ULONG)size);
    return ok ? 0 : -1;
}

int win32_rumble(
    void *state, uint32_t device_id,
    int32_t low, int32_t high, uint32_t duration_ms) {
    win32_state *st = (win32_state *)state;
    if (!st) return -1;
    if (st->xinput_set_state) {
        win32_xinput_device *found = NULL;
        for (size_t i = 0; i < 4; ++i) {
            win32_xinput_device *dev = &st->xinput_devices[i];
            if (dev->token &&
                tactus_backend_device_id(st->host, dev->token) == device_id) {
                found = dev;
                break;
            }
        }
        if (found) {
            win32_xinput_vibration vibration;
            if (duration_ms == 0 || (low <= 0 && high <= 0)) {
                vibration.wLeftMotorSpeed = 0;
                vibration.wRightMotorSpeed = 0;
                found->rumble_deadline_ms = 0;
            } else {
                if (low < 0) low = 0;
                if (low > 65535) low = 65535;
                if (high < 0) high = 0;
                if (high > 65535) high = 65535;
                vibration.wLeftMotorSpeed = (WORD)low;
                vibration.wRightMotorSpeed = (WORD)high;
                found->rumble_deadline_ms =
                    GetTickCount64() + duration_ms;
            }
            return st->xinput_set_state(
                       found->index, &vibration) == ERROR_SUCCESS
                ? 0 : -1;
        }
    }
    for (size_t i = 0; i < st->winrt_device_count; ++i) {
        win32_winrt_device *dev = &st->winrt_devices[i];
        if (!dev->token || !dev->gamepad ||
            tactus_backend_device_id(st->host, dev->token) != device_id) {
            continue;
        }
        double left = 0.0;
        double right = 0.0;
        if (duration_ms == 0 || (low <= 0 && high <= 0)) {
            dev->rumble_deadline_ms = 0;
        } else {
            if (low < 0) low = 0;
            if (low > 65535) low = 65535;
            if (high < 0) high = 0;
            if (high > 65535) high = 65535;
            left = (double)low / 65535.0;
            right = (double)high / 65535.0;
            dev->rumble_deadline_ms = GetTickCount64() + duration_ms;
        }
        return win32_winrt_put_vibration(
                   dev->gamepad, left, right) >= 0 ? 0 : -1;
    }
    return -1;
}
