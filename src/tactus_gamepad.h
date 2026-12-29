/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Shared standard-gamepad layout and state-diff helpers used by the Windows
 * XInput/WinRT and macOS GameController adapters. Keeps control metadata and
 * edge-detection semantics identical across those backends.
 */
#ifndef TACTUS_GAMEPAD_H
#define TACTUS_GAMEPAD_H

#include "tactus_common.h"

#include <string.h>

typedef struct tactus_gamepad_button_spec {
    uint32_t mask;
    tact_control_role role;
    const char *name;
} tactus_gamepad_button_spec;

typedef struct tactus_gamepad_axis_spec {
    tact_control_role role;
    const char *name;
    int32_t min;
    int32_t max;
} tactus_gamepad_axis_spec;

typedef struct tactus_gamepad_layout {
    uint32_t native_type;
    uint32_t vendor_id;
    const char *device_name;
    const char *button_name; /* fallback when a button spec name is NULL */
    const char *axis_name;   /* fallback when an axis spec name is NULL */
    const tactus_gamepad_button_spec *buttons;
    size_t button_count;
    const tactus_gamepad_axis_spec *axes;
    size_t axis_count;
    uint32_t button_usage_page;
    uint32_t axis_usage_page;
    uint32_t axis_usage_base;
    int axis_usage_indexed;
    int sequential_button_codes;
    int sequential_axis_codes;
    uint32_t rumble_max; /* 0 when the device has no rumble output */
} tactus_gamepad_layout;

static inline int tactus_gamepad_register_layout(
    const tact_host *host, const tactus_gamepad_layout *layout,
    tactus_device_token **token, uint32_t *button_ids, uint32_t *axis_ids) {
    if (!host || !layout || !token || !button_ids || !axis_ids) return -1;
    if (layout->button_count > 32 || layout->axis_count > 32) return -1;
    if (layout->button_count + layout->axis_count > 32) return -1;

    tactus_control_desc controls[32];
    memset(controls, 0, sizeof(controls));
    for (size_t i = 0; i < layout->button_count; ++i) {
        const tactus_gamepad_button_spec *spec = &layout->buttons[i];
        controls[i] = (tactus_control_desc){
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = spec->role,
            .usage_page = layout->button_usage_page,
            .usage = layout->button_usage_page ? (uint32_t)i + 1u : 0u,
            .native_type = layout->native_type,
            .native_code = layout->sequential_button_codes
                ? (uint32_t)i + 1u : spec->mask,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = spec->name ? spec->name : layout->button_name,
        };
        button_ids[i] = (uint32_t)i + 1u;
    }
    for (size_t i = 0; i < layout->axis_count; ++i) {
        const tactus_gamepad_axis_spec *spec = &layout->axes[i];
        controls[layout->button_count + i] = (tactus_control_desc){
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = spec->min < 0 ? (uint32_t)TACT_CONTROL_FLAG_BIPOLAR : 0u,
            .role = spec->role,
            .usage_page = layout->axis_usage_page,
            .usage = layout->axis_usage_indexed
                ? layout->axis_usage_base + (uint32_t)i
                : layout->axis_usage_base,
            .native_type = layout->native_type,
            .native_code = layout->sequential_axis_codes
                ? (uint32_t)(layout->button_count + i) + 1u : (uint32_t)i,
            .min_value = spec->min,
            .max_value = spec->max,
            .neutral_value = 0,
            .name = spec->name ? spec->name : layout->axis_name,
        };
        axis_ids[i] = (uint32_t)(layout->button_count + i) + 1u;
    }

    const tactus_output_desc rumble = {
        .kind = TACT_OUTPUT_KIND_RUMBLE,
        .native_type = layout->native_type,
        .min_value = 0,
        .max_value = (int32_t)layout->rumble_max,
        .name = "Rumble",
    };
    const tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .vendor_id = layout->vendor_id,
        .name = layout->device_name,
        .controls = controls,
        .control_count = layout->button_count + layout->axis_count,
        .outputs = layout->rumble_max ? &rumble : NULL,
        .output_count = layout->rumble_max ? 1u : 0u,
    };
    *token = tactus_backend_register_device(host, &desc);
    return *token ? 0 : -1;
}

/*
 * Compare the current button/axis snapshot against cached state and append
 * changed controls to entries. On the first sample only nonzero values are
 * emitted; later samples also emit transitions back to zero. Updates last_*
 * and returns the number of entries written (at most capacity).
 */
static inline size_t tactus_gamepad_diff_state(
    tactus_frame_entry *entries, size_t capacity,
    const uint32_t *button_masks, const uint32_t *button_ids,
    size_t button_count, uint32_t buttons, uint32_t *last_buttons,
    const int32_t *axes, const uint32_t *axis_ids, size_t axis_count,
    int32_t *last_axes, int has_state) {
    size_t count = 0;
    for (size_t i = 0; i < button_count; ++i) {
        const int32_t value = (buttons & button_masks[i]) ? 1 : 0;
        const int32_t previous =
            (*last_buttons & button_masks[i]) ? 1 : 0;
        if (!has_state || value != previous) {
            if ((value != 0 || has_state) && count < capacity) {
                entries[count++] = (tactus_frame_entry){
                    .control_id = button_ids[i],
                    .value = value,
                };
            }
        }
    }
    *last_buttons = buttons;
    for (size_t i = 0; i < axis_count; ++i) {
        if (!has_state || axes[i] != last_axes[i]) {
            if ((axes[i] != 0 || has_state) && count < capacity) {
                entries[count++] = (tactus_frame_entry){
                    .control_id = axis_ids[i],
                    .value = axes[i],
                };
            }
        }
        last_axes[i] = axes[i];
    }
    return count;
}

#endif /* TACTUS_GAMEPAD_H */
