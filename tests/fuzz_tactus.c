/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Fuzz/smoke harness for malformed scalar input, fixed-point normalization,
 * and Linux mapping tables.
 *
 * Build standalone (default) for a deterministic smoke run, or with
 * -DTACTUS_FUZZ_LIBFUZZER and -fsanitize=fuzzer to drive LLVMFuzzerTestOneInput
 * from libFuzzer/AFL-style corpora.
 */
#include "../src/tactus_internal.h"

#if defined(__linux__)
#include "../src/tactus_linux_map.h"
#endif

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t load_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t load_u64(const uint8_t *p) {
    return (uint64_t)load_u32(p) | ((uint64_t)load_u32(p + 4) << 32);
}

static int fuzz_once(const uint8_t *data, size_t size) {
    if (!data || size < 24) return 0;

    /* Normalization: arbitrary int32 logical bounds, target bounds, and raw
     * values must either be rejected or produce a bounded, monotonic result. */
    const int32_t lmin = (int32_t)load_u32(data + 0);
    const int32_t lmax = (int32_t)load_u32(data + 4);
    const int32_t tmin = (int32_t)load_u32(data + 8);
    const int32_t tmax = (int32_t)load_u32(data + 12);
    const int64_t raw = (int64_t)load_u64(data + 16);
    int32_t out = INT32_C(0x5a5a5a5a);
    const int ok = tactus_normalize_axis(raw, lmin, lmax, tmin, tmax, &out);
    if (lmax <= lmin || tmax <= tmin) {
        if (ok != 0 || out != INT32_C(0x5a5a5a5a)) return 1;
    } else {
        if (ok != 1 || out < tmin || out > tmax) return 1;
        int32_t low = 0, high = 0, high_raw = 0;
        if (!tactus_normalize_axis(INT64_MIN, lmin, lmax, tmin, tmax, &low))
            return 1;
        if (!tactus_normalize_axis(INT64_MAX, lmin, lmax, tmin, tmax, &high))
            return 1;
        if (!tactus_normalize_axis((int64_t)lmax, lmin, lmax, tmin, tmax, &high_raw))
            return 1;
        if (low != tmin || high != tmax || high_raw != tmax) return 1;
        if (out < low || out > high_raw) return 1;
    }

    /* Null output must be handled without touching anything. */
    if (tactus_normalize_axis(raw, lmin, lmax, tmin, tmax, NULL) != 0) return 1;

    /* HID bitfield extraction and logical-value decoding with arbitrary
     * malformed report layouts, widths, offsets, and ranges. */
    for (unsigned variant = 0; variant < 4; ++variant) {
        const uint32_t descriptor_word = load_u32(data + variant * 4u);
        const unsigned width = descriptor_word % 40u;
        const size_t offset =
            (size_t)(load_u32(data + 16u) % (uint32_t)(size + 1u));
        uint32_t extracted = UINT32_C(0xdeadbeef);
        const int extracted_ok = tactus_hid_extract_bits(
            data, size, offset, width, &extracted);
        const int in_bounds =
            width > 0 && width <= 32 && size <= SIZE_MAX / 8u &&
            offset <= SIZE_MAX - width &&
            offset + width <= size * 8u;
        if (extracted_ok != in_bounds) return 1;
        if (extracted_ok) {
            uint32_t expected = 0;
            for (unsigned bit = 0; bit < width; ++bit) {
                const size_t absolute = offset + bit;
                expected |= (uint32_t)(
                    (data[absolute / 8u] >> (absolute % 8u)) & 1u)
                    << bit;
            }
            if (extracted != expected) return 1;
        }

        const tactus_control_kind kind =
            (tactus_control_kind)(1 + (data[variant] % 5u));
        int32_t decoded = INT32_C(0x5a5a5a5a);
        const uint32_t decoded_raw = load_u32(data + 12u + variant * 3u);
        const int decoded_ok = tactus_hid_decode_value(
            kind, lmin, lmax, tmin, tmax, width, decoded_raw, &decoded);
        if (decoded_ok) {
            if (kind == TACTUS_CONTROL_KIND_BUTTON &&
                (decoded < 0 || decoded > 1)) return 1;
            if (kind == TACTUS_CONTROL_KIND_HAT &&
                (decoded < 1 || decoded > 8)) return 1;
            if (kind == TACTUS_CONTROL_KIND_ABSOLUTE_AXIS &&
                (decoded < tmin || decoded > tmax)) return 1;
        }
        if (lmin < 0 && (width == 0 || width > 32) &&
            (kind != TACTUS_CONTROL_KIND_RELATIVE_AXIS) &&
            decoded_ok) {
            return 1;
        }
    }
    if (tactus_hid_extract_bits(data, size, 0, 8, NULL) != 0) return 1;
    if (tactus_hid_decode_value(
            TACTUS_CONTROL_KIND_BUTTON, 0, 1, 0, 1, 1, 0, NULL) != 0) {
        return 1;
    }

    /* Event helper robustness against arbitrary byte patterns. */
    tactus_event event;
    memset(&event, 0, sizeof(event));
    const size_t copy = size < sizeof(event) ? size : sizeof(event);
    memcpy(&event, data, copy);
    (void)tactus_event_is_device_added(&event);
    (void)tactus_event_is_device_removed(&event);
    (void)tactus_event_is_control(&event);
    (void)tactus_event_is_axis(&event);
    (void)tactus_event_is_synthetic(&event);
    (void)tactus_event_is_resync(&event);
    if (tactus_event_is_device_added(NULL) || tactus_event_is_resync(NULL))
        return 1;

#if defined(__linux__)
    /* Linux mapping tables accept arbitrary unsigned values and must return
     * valid enum encodings without out-of-bounds mutation. */
    for (size_t i = 0; i + 4 <= size && i < 64; i += 4) {
        const unsigned code = load_u32(data + i);
        const tactus_control_role role = tactus_linux_keycode_to_role(code);
        const tactus_control_role button = tactus_linux_button_to_role(code);
        const tactus_control_role gamepad =
            tactus_linux_gamepad_button_to_role(code);
        if ((unsigned)role > (unsigned)TACTUS_ROLE_SWITCH_TABLET_MODE ||
            (unsigned)button > (unsigned)TACTUS_ROLE_SWITCH_TABLET_MODE ||
            (unsigned)gamepad > (unsigned)TACTUS_ROLE_SWITCH_TABLET_MODE)
            return 1;
        (void)tactus_linux_keycode_to_hid_usage(code);
        (void)tactus_linux_media_keycode_to_hid_usage(code);
    }
#endif
    return 0;
}

#ifndef TACTUS_FUZZ_LIBFUZZER
static uint64_t rng_state = UINT64_C(0x9e3779b97f4a7c15);
static uint32_t next_u32(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)(rng_state >> 16);
}

int main(void) {
    static const int32_t edges[] = {
        INT32_MIN, INT32_MIN + 1, -1073741824, -32768, -1, 0,
        1, 32767, 1073741824, INT32_MAX - 1, INT32_MAX
    };
    uint8_t input[64];
    /* Deterministic edge-corpus sweep. */
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); ++i) {
        for (size_t j = 0; j < sizeof(edges) / sizeof(edges[0]); ++j) {
            uint64_t a = (uint32_t)edges[i];
            uint64_t b = (uint32_t)edges[j];
            uint32_t c = (uint32_t)edges[(i + j) % (sizeof(edges) / sizeof(edges[0]))];
            uint32_t d = (uint32_t)edges[(i * 3 + j) % (sizeof(edges) / sizeof(edges[0]))];
            memset(input, 0, sizeof(input));
            memcpy(input + 0, &a, 4);
            memcpy(input + 4, &b, 4);
            memcpy(input + 8, &c, 4);
            memcpy(input + 12, &d, 4);
            uint64_t raw = (uint64_t)a << 32 | (uint64_t)b;
            memcpy(input + 16, &raw, 8);
            if (fuzz_once(input, sizeof(input)) != 0) return 1;
        }
    }
    /* Pseudorandom malformed inputs. */
    for (unsigned iter = 0; iter < 10000; ++iter) {
        for (size_t i = 0; i < sizeof(input); ++i) input[i] = (uint8_t)next_u32();
        const size_t size = 24 + (next_u32() % (sizeof(input) - 23));
        if (fuzz_once(input, size) != 0) return 1;
    }
    return 0;
}
#else
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    return fuzz_once(data, size);
}
#endif
