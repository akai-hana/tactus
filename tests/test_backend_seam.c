/* SPDX-License-Identifier: MPL-2.0 */
/* External integration test for the public deterministic test seam. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <tactus.h>
#include <tactus_test.h>

static int failures = 0;
#define TEST_FAIL(...) do { \
    fprintf(stderr, __VA_ARGS__); \
    ++failures; \
} while (0)
#include "test_util.h"

static void drain_all(tact *input, tact_event *out, size_t cap, size_t *count) {
    *count = 0;
    for (;;) {
        const size_t got = tact_drain(input, out + *count, cap - *count);
        if (got == 0) break;
        *count += got;
        if (*count == cap) break;
    }
}

int main(void) {
    char error[256] = {0};
    tact_config config = tact_config_default();
    config.backend = TACT_BACKEND_TEST;
    config.error = error;
    config.error_capacity = sizeof error;
    tact *input = tact_open(&config);
    CHECK(input != NULL);
    if (!input) return 1;
    const tact_capabilities *caps = tact_capabilities_get(input);
    CHECK(caps && caps->backend == TACT_BACKEND_TEST);
    CHECK(caps && (caps->flags & TACT_FEATURE_GAMEPAD) != 0);
    CHECK(caps && (caps->flags & TACT_FEATURE_GESTURES) != 0);
    tact_control_desc button = {0};
    button.name = "South";
    button.kind = TACT_CONTROL_KIND_BUTTON;
    button.role = TACT_ROLE_GAMEPAD_SOUTH;
    button.min_value = 0;
    button.max_value = 1;
    button.neutral_value = 0;
    tact_device_desc device = {0};
    device.name = "Public Test Pad";
    device.controls = &button;
    device.control_count = 1;
    device.max_contacts = 1;
    uint32_t device_id = 0;
    CHECK(tact_test_add_device(input, &device, &device_id) == 0);
    CHECK(device_id != 0);
    tact_frame_entry resync = {0};
    resync.control_id = 1;
    resync.value = 0;
    CHECK(tact_test_set_resync(input, device_id, &resync, 1) == 0);

    /* Capture activation and synthetic resync are visible through the drain. */
    CHECK(tact_set_capture(input, 1, 1) == 0);
    CHECK(tact_test_barrier(input, 1000) == 0);
    tact_event events[128];
    size_t count = 0;
    drain_all(input, events, 128, &count);
    int saw_sync = 0;
    for (size_t i = 0; i < count; ++i) {
        if ((events[i].flags & (TACT_EVENT_FLAG_SYNTHETIC |
                                TACT_EVENT_FLAG_RESYNC)) ==
            (TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC)) {
            saw_sync = 1;
        }
    }
    CHECK(saw_sync);

    tact_frame_entry entry = {0};
    entry.control_id = 1;
    entry.value = 1;
    CHECK(tact_test_submit_frame(input, device_id, 0, 0, &entry, 1) == 0);
    const tact_contact_event contact = {
        .contact_id = 1,
        .phase = TACT_CONTACT_PHASE_BEGIN,
        .tool = TACT_CONTACT_TOOL_FINGER,
        .x = 100,
        .y = 200,
        .pressure = 100,
    };
    CHECK(tact_test_submit_contact(input, device_id, 0, &contact) == 0);
    const tact_gesture_event gesture = {
        .kind = TACT_GESTURE_PINCH,
        .phase = TACT_GESTURE_PHASE_UPDATE,
        .fingers = 2,
        .scale = TACT_AXIS_FULL_SCALE,
        .rotation = 500,
    };
    CHECK(tact_test_submit_gesture(input, device_id, 0, &gesture) == 0);
    CHECK(tact_test_submit_text(input, device_id, 0, 'A') == 0);
    CHECK(tact_test_barrier(input, 1000) == 0);
    drain_all(input, events, 128, &count);
    int saw_button = 0, saw_contact = 0, saw_gesture = 0, saw_text = 0;
    for (size_t i = 0; i < count; ++i) {
        if (events[i].type == TACT_EVENT_CONTROL &&
            events[i].role == TACT_ROLE_GAMEPAD_SOUTH &&
            events[i].value == 1) saw_button = 1;
        if (events[i].type == TACT_EVENT_CONTACT) saw_contact = 1;
        if (events[i].type == TACT_EVENT_GESTURE) saw_gesture = 1;
        if (events[i].type == TACT_EVENT_TEXT &&
            events[i].data.codepoint == 'A') saw_text = 1;
    }
    CHECK(saw_button && saw_contact && saw_gesture && saw_text);

    const tact_output_desc output = {
        .name = "LED",
        .kind = TACT_OUTPUT_KIND_LED,
    };
    tact_device_desc with_output = device;
    with_output.outputs = &output;
    with_output.output_count = 1;
    uint32_t second_id = 0;
    CHECK(tact_test_add_device(input, &with_output, &second_id) == 0);
    CHECK(tact_set_output(input, second_id, 1, 1) == 0);
    CHECK(tact_test_barrier(input, 1000) == 0);
    uint32_t out_device = 0, out_id = 0;
    int32_t value = 0;
    CHECK(tact_test_last_output(input, &out_device, &out_id, &value,
                                NULL, NULL, NULL) == 0);
    CHECK(out_device == second_id && out_id == 1 && value == 1);

    tact_test_pause(input);
    CHECK(tact_test_barrier(input, 20) == -1);
    tact_test_resume(input);
    CHECK(tact_test_barrier(input, 1000) == 0);

    tact_test_resume(input);
    CHECK(tact_test_submit_frame(input, device_id, 0, 0, &entry, 1) == 0);
    CHECK(tact_test_remove_device(input, device_id) == 0);
    CHECK(tact_test_barrier(input, 1000) == 0);
    CHECK(tact_set_capture(input, 1, 1) == 0);
    CHECK(tact_set_output(input, 999, 1, 1) == -1);
    CHECK(tact_test_add_device(input, NULL, NULL) == -1);

    tact_test_resume(input);
    tact_close(input);
    if (failures) {
        fprintf(stderr, "test_backend_seam: %d failure(s)\n", failures);
        return 1;
    }
    puts("test_backend_seam: ok");
    return 0;
}
