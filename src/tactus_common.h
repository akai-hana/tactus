/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Internal definitions shared by the core and compiled-in backends: common
 * limits, legacy type aliases, and pure mapping helpers. This header owns
 * shared inline helpers that are also exposed to out-of-tree backends via
 * tactus_backend.h; it does not include platform or threading headers.
 */
#ifndef TACTUS_COMMON_H
#define TACTUS_COMMON_H

#include "tactus_backend.h"

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#define TACTUS_MAX_CONTACTS 64u

/* Internal aliases for public descriptor/submission types. */
typedef tact_control_desc tactus_control_desc;
typedef tact_output_desc tactus_output_desc;
typedef tact_device_desc tactus_device_desc;
typedef tact_frame_entry tactus_frame_entry;
typedef tact_submit_time tactus_submit_time;

/* Core utility functions defined in tactus.c/tactus_hid.c. */
int tactus_timestamp_from_usec(uint64_t usec, uint64_t *out_ns);
int tactus_timestamp_from_timespec(
    int64_t sec, int64_t usec, uint64_t *out_ns);
int tactus_timestamp_from_ticks(
    uint64_t ticks, uint64_t numer, uint64_t denom, uint64_t *out_ns);

/*
 * Integer fixed-point axis normalization. Maps raw in [logical_min,
 * logical_max] linearly to [target_min, target_max] with saturation and
 * nearest-integer rounding (ties round toward +infinity). Returns 0 for
 * invalid ranges (logical_max <= logical_min or target_max <= target_min)
 * without writing out; returns 1 on success. Tactus axis target spans are at
 * most 2^31, keeping the intermediate 64-bit product in range for int32
 * logical bounds.
 */
static inline int tactus_normalize_axis(
    int64_t raw,
    int32_t logical_min,
    int32_t logical_max,
    int32_t target_min,
    int32_t target_max,
    int32_t *out) {
    if (!out || logical_max <= logical_min || target_max <= target_min) {
        return 0;
    }
    if (raw < (int64_t)logical_min) raw = logical_min;
    if (raw > (int64_t)logical_max) raw = logical_max;
    const uint64_t delta = (uint64_t)(raw - (int64_t)logical_min);
    const uint64_t logical_span =
        (uint64_t)((int64_t)logical_max - (int64_t)logical_min);
    const uint64_t target_span =
        (uint64_t)((int64_t)target_max - (int64_t)target_min);
    /* Both spans and delta are <= 2^32 - 1, so their unsigned product fits
     * exactly in uint64_t even for full int32 logical and target bounds. */
    const uint64_t scaled = delta * target_span;
    uint64_t quotient = scaled / logical_span;
    const uint64_t remainder = scaled % logical_span;
    if (remainder * 2u >= logical_span) quotient++;
    const int64_t result = (int64_t)target_min + (int64_t)quotient;
    *out = (int32_t)result;
    return 1;
}

/*
 * Portable HID field helpers used by the Windows HID report path and fuzz
 * tests. A HID report is a little-endian bit-packed byte stream. Extract at
 * most 32 bits starting at an arbitrary bit offset; reject NULL/out-of-range
 * offsets, zero/oversized widths, and arithmetic overflow. On success the
 * unchecked unsigned field value is stored in *out.
 */
static inline int tactus_hid_extract_bits(
    const uint8_t *report,
    size_t report_size,
    size_t bit_offset,
    unsigned bit_size,
    uint32_t *out) {
    if (!report || !out || bit_size == 0 || bit_size > 32 ||
        report_size > SIZE_MAX / 8u) {
        return 0;
    }
    if (bit_offset > SIZE_MAX - bit_size) return 0;
    if (bit_offset + bit_size > report_size * 8u) return 0;
    uint32_t value = 0;
    for (unsigned i = 0; i < bit_size; ++i) {
        const size_t bit = bit_offset + i;
        const uint8_t byte = report[bit / 8u];
        value |= (uint32_t)((byte >> (bit % 8u)) & 1u) << i;
    }
    *out = value;
    return 1;
}

/*
 * Decode one HID usage value according to a control's kind, logical range,
 * target range, and field width. Negative logical bounds imply a signed
 * two's-complement field of bit_size bits; non-negative bounds leave the
 * field unsigned. Buttons map to 0..1, hats to 1..8, absolute axes to the
 * supplied target range, and relative axes preserve raw deltas clamped to
 * int32. Returns 0 for invalid kinds/ranges/widths without writing *out.
 */
static inline int tactus_hid_decode_value(
    tact_control_kind kind,
    int32_t logical_min,
    int32_t logical_max,
    int32_t target_min,
    int32_t target_max,
    unsigned bit_size,
    uint32_t raw,
    int32_t *out) {
    if (!out) return 0;
    int64_t raw_value;
    if (logical_min < 0) {
        if (bit_size == 0 || bit_size > 32) return 0;
        uint32_t value = raw;
        if (bit_size < 32u) {
            const uint32_t mask = (UINT32_C(1) << bit_size) - 1u;
            value &= mask;
            if ((value & (UINT32_C(1) << (bit_size - 1u))) != 0) {
                value |= ~mask;
            }
        }
        raw_value = (int64_t)(int32_t)value;
    } else {
        raw_value = (int64_t)raw;
    }

    int32_t value = 0;
    switch (kind) {
        case TACT_CONTROL_KIND_BUTTON:
            if (!tactus_normalize_axis(
                    raw_value, logical_min, logical_max, 0, 1, &value)) {
                return 0;
            }
            break;
        case TACT_CONTROL_KIND_HAT:
            if (!tactus_normalize_axis(
                    raw_value, logical_min, logical_max, 1, 8, &value)) {
                return 0;
            }
            break;
        case TACT_CONTROL_KIND_ABSOLUTE_AXIS:
            if (!tactus_normalize_axis(
                    raw_value, logical_min, logical_max,
                    target_min, target_max, &value)) {
                return 0;
            }
            break;
        case TACT_CONTROL_KIND_RELATIVE_AXIS:
            if (raw_value > INT32_MAX) raw_value = INT32_MAX;
            if (raw_value < INT32_MIN) raw_value = INT32_MIN;
            value = (int32_t)raw_value;
            break;
        default:
            return 0;
    }
    *out = value;
    return 1;
}

/*
 * Shared HID usage interpretation used by HID transport backends and tests.
 * Platform backends still own discovery, report delivery, permissions, and
 * native output transport; these helpers keep device classification and
 * control-role mapping identical across transports.
 */
uint32_t tactus_hid_device_class(uint32_t page, uint32_t usage);
tact_control_role tactus_hid_keyboard_usage_to_role(uint32_t usage);
uint32_t tactus_hid_keyboard_role_to_usage(tact_control_role role);
tact_control_role tactus_hid_consumer_usage_to_role(uint32_t usage);
tact_control_role tactus_hid_gamepad_button_to_role(uint32_t usage);
tact_control_role tactus_hid_pointer_button_to_role(uint32_t usage);
tact_control_role tactus_hid_control_role(
    uint32_t class_flags, uint32_t page, uint32_t usage, int axis);

#endif /* TACTUS_COMMON_H */
