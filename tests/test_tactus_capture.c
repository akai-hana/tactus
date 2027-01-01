/* SPDX-License-Identifier: MPL-2.0 */
/* Capture/resync, reserve, and concurrent snapshot tests. */

#include "test_tactus_common.h"

int test_normalization_and_frames(void) {
    tact *t = new_captured_test();
    CHECK(t != NULL);

    const tactus_control_desc controls[] = {
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_GAMEPAD_SOUTH,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "button",
        },
        {
            .kind = TACT_CONTROL_KIND_SWITCH,
            .role = TACT_ROLE_SWITCH_LID,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "switch",
        },
        {
            .kind = TACT_CONTROL_KIND_HAT,
            .role = TACT_ROLE_NONE,
            .min_value = 0,
            .max_value = 8,
            .neutral_value = 0,
            .name = "hat",
        },
        {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_POINTER_X,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .name = "relative",
            .unit = "counts",
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = TACT_CONTROL_FLAG_BIPOLAR,
            .role = TACT_ROLE_GAMEPAD_LEFT_STICK_X,
            .min_value = -TACT_AXIS_FULL_SCALE,
            .max_value = TACT_AXIS_FULL_SCALE,
            .neutral_value = 0,
            .name = "stick",
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .role = TACT_ROLE_GAMEPAD_RIGHT_TRIGGER,
            .min_value = 0,
            .max_value = TACT_AXIS_FULL_SCALE,
            .neutral_value = 0,
            .name = "trigger",
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .role = TACT_ROLE_JOYSTICK_X,
            .min_value = -100,
            .max_value = 300,
            .neutral_value = 0,
            .name = "asymmetric",
        },
    };
    tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 1,
        .product_id = 2,
        .name = "Normalization",
        .controls = controls,
        .control_count = (uint32_t)ARRAY_LEN(controls),
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    tact_event events[32];
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));

    const int32_t scale = TACT_AXIS_FULL_SCALE;
    tactus_frame_entry first[] = {
        {0, 1, 0},
        {1, 42, 0},
        {2, 42, 0},
        {3, 9, 0},
        {4, -123, 0},
        {5, INT32_MIN, 0},
        {6, INT32_MAX, 0},
        {7, -1000, 0},
        {7, 999, 0},
        {8, 5, 0},
    };
    tactus_test_clock_set(4000);
    CHECK_EQ(tact_test_submit_frame(
                 t, id, 0, 0, first, ARRAY_LEN(first)),
             0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 8);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 1));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, 0, 1, 2,
                       TACT_ROLE_SWITCH_LID, 1, 1));
    CHECK(expect_event(&events[2], TACT_EVENT_CONTROL, 0, 1, 3,
                       TACT_ROLE_NONE, 8, 1));
    CHECK(expect_event(&events[3], TACT_EVENT_AXIS, 0, 1, 4,
                       TACT_ROLE_POINTER_X, -123, 1));
    CHECK(expect_event(&events[4], TACT_EVENT_AXIS, 0, 1, 5,
                       TACT_ROLE_GAMEPAD_LEFT_STICK_X, -scale, 1));
    CHECK(expect_event(&events[5], TACT_EVENT_AXIS, 0, 1, 6,
                       TACT_ROLE_GAMEPAD_RIGHT_TRIGGER, scale, 1));
    CHECK(expect_event(&events[6], TACT_EVENT_AXIS, 0, 1, 7,
                       TACT_ROLE_JOYSTICK_X, -100, 1));
    CHECK(expect_event(&events[7], TACT_EVENT_AXIS, 0, 1, 7,
                       TACT_ROLE_JOYSTICK_X, 300, 1));
    for (size_t i = 0; i < 8; ++i) CHECK_U64(events[i].timestamp_ns, 4000);
    CHECK_U64(events[0].timestamp_ns, events[7].timestamp_ns);

    tact_device_list *list = tact_load_devices(t);
    CHECK(list && list->count == 1);
    const tact_device_info *dev = tact_find_device(list, id);
    CHECK(dev != NULL);
    const tact_control_info *c = tact_find_control(dev, 1);
    CHECK(c && c->flags == TACT_CONTROL_FLAG_VALUE_VALID && c->value == 1);
    c = tact_find_control(dev, 2);
    CHECK(c && c->flags == TACT_CONTROL_FLAG_VALUE_VALID && c->value == 1);
    c = tact_find_control(dev, 3);
    CHECK(c && c->flags == TACT_CONTROL_FLAG_VALUE_VALID && c->value == 8);
    c = tact_find_control(dev, 4);
    CHECK(c && c->flags == 0 && c->value == 0);
    c = tact_find_control(dev, 5);
    CHECK(c && (c->flags & TACT_CONTROL_FLAG_VALUE_VALID) &&
          c->value == -scale);
    c = tact_find_control(dev, 6);
    CHECK(c && (c->flags & TACT_CONTROL_FLAG_VALUE_VALID) &&
          c->value == scale);
    c = tact_find_control(dev, 7);
    CHECK(c && (c->flags & TACT_CONTROL_FLAG_VALUE_VALID) &&
          c->value == 300);
    tact_unload_devices(list);

    tactus_frame_entry second[] = {
        {1, 0, 0},
        {3, -5, 0},
        {4, INT32_MIN, 0},
    };
    tactus_test_clock_set(4321);
    CHECK_EQ(tact_test_submit_frame(
                 t, id, 5555, 0, second, ARRAY_LEN(second)),
             0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 3);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 0, 2));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, 0, 1, 3,
                       TACT_ROLE_NONE, 0, 2));
    CHECK(expect_event(&events[2], TACT_EVENT_AXIS, 0, 1, 4,
                       TACT_ROLE_POINTER_X, INT32_MIN, 2));
    for (size_t i = 0; i < 3; ++i) CHECK_U64(events[i].timestamp_ns, 5555);

    tactus_frame_entry explicit_frame[] = {{2, 0, 0}};
    CHECK_EQ(tact_test_submit_frame(t, id, 6666, 77, explicit_frame, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 2,
                       TACT_ROLE_SWITCH_LID, 0, 77));
    CHECK_U64(events[0].timestamp_ns, 6666);

    tactus_frame_entry auto_after_explicit[] = {{1, 99, 0}};
    CHECK_EQ(tact_test_submit_frame(
                 t, id, 0, 0, auto_after_explicit, 1),
             0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 78));
    CHECK_U64(events[0].timestamp_ns, 4321);

    /* Second device has an independent frame sequence. */
    tactus_device_desc desc2 = {
        .class_flags = TACT_DEVICE_CLASS_KEYBOARD,
        .name = "Independent",
        .controls = &controls[0],
        .control_count = 1,
    };
    uint32_t id2 = 0;
    CHECK_EQ(tact_test_add_device(t, &desc2, &id2), 0);
    CHECK_EQ(id2, 2);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 2, 0,
                       TACT_ROLE_NONE, 0, 0));
    tactus_frame_entry second_dev[] = {{1, 1, 0}};
    CHECK_EQ(tact_test_submit_frame(t, id2, 0, 0, second_dev, 1), 0);
    CHECK_EQ(tact_test_submit_frame(t, id, 0, 0, second_dev, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 2);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 2, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 1));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 79));
    CHECK_U64(events[0].timestamp_ns, 4321);
    CHECK_U64(events[1].timestamp_ns, 4321);

    /* Unknown devices and zero-length frames are harmless; bad args fail. */
    CHECK_EQ(tact_test_submit_frame(t, 999, 0, 0, second_dev, 1), 0);
    CHECK_EQ(tact_test_submit_frame(t, id, 0, 0, NULL, 0), 0);
    CHECK_EQ(tact_test_submit_frame(t, 1, 0, 0, NULL, 1), -1);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    list = tact_load_devices(t);
    CHECK(list && list->count == 2);
    dev = tact_find_device(list, id);
    CHECK(dev != NULL);
    c = tact_find_control(dev, 1);
    CHECK(c && c->flags == TACT_CONTROL_FLAG_VALUE_VALID && c->value == 1);
    c = tact_find_control(dev, 3);
    CHECK(c && c->flags == TACT_CONTROL_FLAG_VALUE_VALID && c->value == 0);
    c = tact_find_control(dev, 4);
    CHECK(c && c->flags == 0 && c->value == 0);
    c = tact_find_control(dev, 5);
    CHECK(c && (c->flags & TACT_CONTROL_FLAG_VALUE_VALID) &&
          c->value == -scale);
    c = tact_find_control(dev, 6);
    CHECK(c && c->flags == TACT_CONTROL_FLAG_VALUE_VALID &&
          c->value == scale);
    c = tact_find_control(dev, 7);
    CHECK(c && c->flags == TACT_CONTROL_FLAG_VALUE_VALID &&
          c->value == 300);
    tact_unload_devices(list);

    tact_close(t);
    tactus_test_clock_clear();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Capture gating, stale flush, state query/resync, neutralization          */
/* ------------------------------------------------------------------------- */

static int snapshot_control_is(
    const tact *t, uint32_t device_id, uint32_t control_id,
    int32_t value, int valid) {
    tact_device_list *list = tact_load_devices(t);
    if (!list) return 0;
    const tact_device_info *dev = tact_find_device(list, device_id);
    const tact_control_info *c = tact_find_control(dev, control_id);
    int ok = 0;
    if (c) {
        const int actual_valid =
            (c->flags & TACT_CONTROL_FLAG_VALUE_VALID) != 0;
        ok = c->value == value && actual_valid == valid;
    }
    tact_unload_devices(list);
    return ok;
}

int test_capture_and_resync(void) {
    tact *t = new_test();
    CHECK(t != NULL);
    tact_event events[32];

    const tactus_control_desc controls[] = {
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_GAMEPAD_SOUTH,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "button",
        },
        {
            .kind = TACT_CONTROL_KIND_SWITCH,
            .role = TACT_ROLE_SWITCH_LID,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "switch",
        },
        {
            .kind = TACT_CONTROL_KIND_HAT,
            .role = TACT_ROLE_NONE,
            .min_value = 0,
            .max_value = 8,
            .neutral_value = 0,
            .name = "hat",
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = TACT_CONTROL_FLAG_BIPOLAR,
            .role = TACT_ROLE_GAMEPAD_LEFT_STICK_X,
            .min_value = -TACT_AXIS_FULL_SCALE,
            .max_value = TACT_AXIS_FULL_SCALE,
            .neutral_value = 0,
            .name = "stick",
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .role = TACT_ROLE_GAMEPAD_RIGHT_TRIGGER,
            .min_value = 0,
            .max_value = TACT_AXIS_FULL_SCALE,
            .neutral_value = 0,
            .name = "trigger",
        },
        {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_POINTER_X,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .name = "relative",
        },
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_POINTER_BUTTON_LEFT,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 1,
            .name = "neutral button",
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = TACT_CONTROL_FLAG_BIPOLAR,
            .role = TACT_ROLE_GAMEPAD_RIGHT_STICK_X,
            .min_value = -TACT_AXIS_FULL_SCALE,
            .max_value = TACT_AXIS_FULL_SCALE,
            .neutral_value = -100,
            .name = "custom neutral",
        },
    };
    tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 10,
        .product_id = 20,
        .name = "Capture Device",
        .controls = controls,
        .control_count = (uint32_t)ARRAY_LEN(controls),
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK(snapshot_control_is(t, 1, 1, 0, 0));
    CHECK(snapshot_control_is(t, 1, 7, 0, 1));

    tactus_frame_entry resync_entries[] = {
        {1, 1, 0},
        {2, 1, 0},
        {4, 12345, 0},
    };
    CHECK_EQ(tact_test_set_resync(
                 t, id, resync_entries, ARRAY_LEN(resync_entries)),
             0);

    /* Inactive frame is dropped; queued stale frame is flushed on entry. */
    tactus_frame_entry stale[] = {{1, 0, 0}};
    tactus_test_clock_set(7000);
    CHECK_EQ(tact_test_submit_frame(t, id, 111111, 50, stale, 1), 0);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 3);
    const uint32_t resync_flags =
        TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC;
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, resync_flags, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 1));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, resync_flags, 1, 2,
                       TACT_ROLE_SWITCH_LID, 1, 1));
    CHECK(expect_event(&events[2], TACT_EVENT_AXIS, resync_flags, 1, 4,
                       TACT_ROLE_GAMEPAD_LEFT_STICK_X, 12345, 1));
    for (size_t i = 0; i < 3; ++i) CHECK_U64(events[i].timestamp_ns, 7000);
    CHECK(snapshot_control_is(t, 1, 1, 1, 1));
    CHECK(snapshot_control_is(t, 1, 2, 1, 1));
    CHECK(snapshot_control_is(t, 1, 4, 12345, 1));

    const int32_t fs = TACT_AXIS_FULL_SCALE;
    tactus_frame_entry live[] = {
        {1, 1, 0},
        {2, 1, 0},
        {3, 3, 0},
        {4, fs / 2, 0},
        {5, fs, 0},
        {6, -7, 0},
        {7, 0, 0},
        {8, 999, 0},
    };
    CHECK_EQ(tact_test_submit_frame(t, id, 0, 0, live, ARRAY_LEN(live)),
             0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 8);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 2));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, 0, 1, 2,
                       TACT_ROLE_SWITCH_LID, 1, 2));
    CHECK(expect_event(&events[2], TACT_EVENT_CONTROL, 0, 1, 3,
                       TACT_ROLE_NONE, 3, 2));
    CHECK(expect_event(&events[3], TACT_EVENT_AXIS, 0, 1, 4,
                       TACT_ROLE_GAMEPAD_LEFT_STICK_X, fs / 2, 2));
    CHECK(expect_event(&events[4], TACT_EVENT_AXIS, 0, 1, 5,
                       TACT_ROLE_GAMEPAD_RIGHT_TRIGGER, fs, 2));
    CHECK(expect_event(&events[5], TACT_EVENT_AXIS, 0, 1, 6,
                       TACT_ROLE_POINTER_X, -7, 2));
    CHECK(expect_event(&events[6], TACT_EVENT_CONTROL, 0, 1, 7,
                       TACT_ROLE_POINTER_BUTTON_LEFT, 0, 2));
    CHECK(expect_event(&events[7], TACT_EVENT_AXIS, 0, 1, 8,
                       TACT_ROLE_GAMEPAD_RIGHT_STICK_X, 999, 2));
    for (size_t i = 0; i < 8; ++i) CHECK_U64(events[i].timestamp_ns, 7000);
    CHECK(snapshot_control_is(t, 1, 1, 1, 1));
    CHECK(snapshot_control_is(t, 1, 2, 1, 1));
    CHECK(snapshot_control_is(t, 1, 3, 3, 1));
    CHECK(snapshot_control_is(t, 1, 4, fs / 2, 1));
    CHECK(snapshot_control_is(t, 1, 5, fs, 1));
    CHECK(snapshot_control_is(t, 1, 6, 0, 0));
    CHECK(snapshot_control_is(t, 1, 7, 0, 1));
    CHECK(snapshot_control_is(t, 1, 8, 999, 1));

    /* Loss of focus/capture neutralizes only transient non-neutral controls. */
    tactus_test_clock_set(8000);
    CHECK_EQ(tact_set_capture(t, 0, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 5);
    const uint32_t syn = TACT_EVENT_FLAG_SYNTHETIC;
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, syn, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 0, 0));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, syn, 1, 3,
                       TACT_ROLE_NONE, 0, 0));
    CHECK(expect_event(&events[2], TACT_EVENT_AXIS, syn, 1, 4,
                       TACT_ROLE_GAMEPAD_LEFT_STICK_X, 0, 0));
    CHECK(expect_event(&events[3], TACT_EVENT_AXIS, syn, 1, 5,
                       TACT_ROLE_GAMEPAD_RIGHT_TRIGGER, 0, 0));
    CHECK(expect_event(&events[4], TACT_EVENT_AXIS, syn, 1, 8,
                       TACT_ROLE_GAMEPAD_RIGHT_STICK_X, -100, 0));
    for (size_t i = 0; i < 5; ++i) CHECK_U64(events[i].timestamp_ns, 8000);
    CHECK(snapshot_control_is(t, 1, 1, 0, 1));
    CHECK(snapshot_control_is(t, 1, 2, 1, 1));
    CHECK(snapshot_control_is(t, 1, 3, 0, 1));
    CHECK(snapshot_control_is(t, 1, 4, 0, 1));
    CHECK(snapshot_control_is(t, 1, 5, 0, 1));
    CHECK(snapshot_control_is(t, 1, 6, 0, 0));
    CHECK(snapshot_control_is(t, 1, 7, 0, 1));
    CHECK(snapshot_control_is(t, 1, 8, -100, 1));

    /* Repeating the current capture state is a no-op. */
    CHECK_EQ(tact_set_capture(t, 0, 1), 0);
    CHECK_EQ(tact_set_capture(t, 0, 0), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    /* Inactive input is dropped without changing state or emitting events. */
    tactus_frame_entry inactive[] = {
        {1, 1, 0},
        {2, 0, 0},
        {3, 4, 0},
        {4, 100, 0},
        {8, 500, 0},
    };
    CHECK_EQ(tact_test_submit_frame(
                 t, id, 1234, 0, inactive, ARRAY_LEN(inactive)),
             0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);
    CHECK(snapshot_control_is(t, 1, 1, 0, 1));
    CHECK(snapshot_control_is(t, 1, 2, 1, 1));
    CHECK(snapshot_control_is(t, 1, 3, 0, 1));
    CHECK(snapshot_control_is(t, 1, 4, 0, 1));
    CHECK(snapshot_control_is(t, 1, 8, -100, 1));

    /* Re-entry flushes and resyncs again with a new frame sequence. */
    tactus_test_clock_set(9000);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 3);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, resync_flags, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 3));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, resync_flags, 1, 2,
                       TACT_ROLE_SWITCH_LID, 1, 3));
    CHECK(expect_event(&events[2], TACT_EVENT_AXIS, resync_flags, 1, 4,
                       TACT_ROLE_GAMEPAD_LEFT_STICK_X, 12345, 3));
    for (size_t i = 0; i < 3; ++i) CHECK_U64(events[i].timestamp_ns, 9000);
    CHECK(snapshot_control_is(t, 1, 1, 1, 1));
    CHECK(snapshot_control_is(t, 1, 2, 1, 1));
    CHECK(snapshot_control_is(t, 1, 4, 12345, 1));

    tactus_frame_entry live2[] = {
        {1, 1, 0},
        {3, 2, 0},
        {4, -50, 0},
    };
    CHECK_EQ(tact_test_submit_frame(t, id, 0, 0, live2, ARRAY_LEN(live2)),
             0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 3);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 4));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, 0, 1, 3,
                       TACT_ROLE_NONE, 2, 4));
    CHECK(expect_event(&events[2], TACT_EVENT_AXIS, 0, 1, 4,
                       TACT_ROLE_GAMEPAD_LEFT_STICK_X, -50, 4));
    CHECK(snapshot_control_is(t, 1, 1, 1, 1));
    CHECK(snapshot_control_is(t, 1, 3, 2, 1));
    CHECK(snapshot_control_is(t, 1, 4, -50, 1));

    /* Losing capture while focus remains is also a release transition. */
    tactus_test_clock_set(10000);
    CHECK_EQ(tact_set_capture(t, 1, 0), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 3);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, syn, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 0, 0));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, syn, 1, 3,
                       TACT_ROLE_NONE, 0, 0));
    CHECK(expect_event(&events[2], TACT_EVENT_AXIS, syn, 1, 4,
                       TACT_ROLE_GAMEPAD_LEFT_STICK_X, 0, 0));
    for (size_t i = 0; i < 3; ++i) CHECK_U64(events[i].timestamp_ns, 10000);
    CHECK(snapshot_control_is(t, 1, 1, 0, 1));
    CHECK(snapshot_control_is(t, 1, 3, 0, 1));
    CHECK(snapshot_control_is(t, 1, 4, 0, 1));
    CHECK(snapshot_control_is(t, 1, 2, 1, 1));

    /* Clearing backend resync avoids synthetic events on entry. */
    CHECK_EQ(tact_test_set_resync(t, id, NULL, 0), 0);
    CHECK_EQ(tact_test_set_resync(t, 999, NULL, 0), -1);
    tactus_test_clock_set(11000);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);
    CHECK(snapshot_control_is(t, 1, 1, 0, 1));
    CHECK(snapshot_control_is(t, 1, 2, 1, 1));
    CHECK(snapshot_control_is(t, 1, 3, 0, 1));
    CHECK(snapshot_control_is(t, 1, 4, 0, 1));

    /* Explicit RESYNC flags through submit_frame get SYNTHETIC added. */
    tactus_frame_entry forced_resync[] = {
        {1, 1, TACT_EVENT_FLAG_RESYNC},
        {6, 3, TACT_EVENT_FLAG_RESYNC},
    };
    CHECK_EQ(tact_test_submit_frame(
                 t, id, 12000, 0, forced_resync, ARRAY_LEN(forced_resync)),
             0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 2);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, resync_flags, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 5));
    CHECK(expect_event(&events[1], TACT_EVENT_AXIS, resync_flags, 1, 6,
                       TACT_ROLE_POINTER_X, 3, 5));
    CHECK_U64(events[0].timestamp_ns, 12000);
    CHECK_U64(events[1].timestamp_ns, 12000);

    tact_close(t);
    tactus_test_clock_clear();
    return 0;
}

int test_capture_rapid_reentry(void) {
    tact *t = new_test();
    CHECK(t != NULL);
    tact_event events[16];

    const tactus_control_desc controls[] = {
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_POINTER_BUTTON_LEFT,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "button",
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = TACT_CONTROL_FLAG_BIPOLAR,
            .role = TACT_ROLE_POINTER_X,
            .min_value = -TACT_AXIS_FULL_SCALE,
            .max_value = TACT_AXIS_FULL_SCALE,
            .neutral_value = 0,
            .name = "axis",
        },
    };
    const tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_POINTER,
        .name = "Rapid Reentry",
        .controls = controls,
        .control_count = (uint32_t)ARRAY_LEN(controls),
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);

    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    const tactus_frame_entry live[] = {{1, 1, 0}, {2, 500, 0}};
    CHECK_EQ(tact_test_submit_frame(t, id, 0, 0, live, 2), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 2);
    CHECK(snapshot_control_is(t, id, 1, 1, 1));
    CHECK(snapshot_control_is(t, id, 2, 500, 1));

    /* Publish leave and re-enter before the input thread observes either.
     * Release neutralization must still run, even though capture is active
     * again, before the entry path proceeds. */
    tactus_test_clock_set(13000);
    tact_test_pause(t);
    CHECK_EQ(tact_set_capture(t, 0, 1), 0);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    tact_test_resume(t);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 2);
    const uint32_t syn = TACT_EVENT_FLAG_SYNTHETIC;
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, syn, id, 1,
                       TACT_ROLE_POINTER_BUTTON_LEFT, 0, 0));
    CHECK(expect_event(&events[1], TACT_EVENT_AXIS, syn, id, 2,
                       TACT_ROLE_POINTER_X, 0, 0));
    CHECK_U64(events[0].timestamp_ns, 13000);
    CHECK_U64(events[1].timestamp_ns, 13000);
    CHECK(snapshot_control_is(t, id, 1, 0, 1));
    CHECK(snapshot_control_is(t, id, 2, 0, 1));

    tact_close(t);
    tactus_test_clock_clear();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* End-to-end critical reserve under ordinary flood                         */
/* ------------------------------------------------------------------------- */

int test_reserve_end_to_end(void) {
    tact *t = new_test();
    CHECK(t != NULL);
    tact_event events[2048];
    tactus_test_clock_set(50000);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);

    const tactus_control_desc controls[] = {
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_POINTER_BUTTON_LEFT,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "left",
        },
        {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_WHEEL_Y,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .name = "wheel",
            .unit = "detents",
        },
    };
    tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_POINTER,
        .name = "Flood Device",
        .controls = controls,
        .control_count = (uint32_t)ARRAY_LEN(controls),
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));

    tactus_frame_entry hold = {1, 1, 0};
    CHECK_EQ(tact_test_submit_frame(t, id, 0, 0, &hold, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_U64(dropped_count(t), 0);

    const size_t flood_count = 2000;
    tactus_frame_entry *flood =
        (tactus_frame_entry *)calloc(flood_count, sizeof(*flood));
    CHECK(flood != NULL);
    for (size_t i = 0; i < flood_count; ++i) {
        flood[i].control_id = 2;
        flood[i].value = (int32_t)i;
    }
    CHECK_EQ(tact_test_submit_frame(t, id, 60000, 0, flood, flood_count), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    const uint64_t dropped =
        (uint64_t)flood_count -
        (uint64_t)(TACTUS_RING_ORDINARY_LIMIT - 1u);
    CHECK_U64(dropped_count(t), dropped);

    /* Ordinary limit is reached, but release neutralization fits in reserve. */
    tactus_test_clock_set(51000);
    CHECK_EQ(tact_set_capture(t, 0, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);

    /* Topology add also survives after the ordinary limit is reached. */
    tactus_device_desc hotplug = {
        .class_flags = TACT_DEVICE_CLASS_KEYBOARD,
        .name = "Hotplug During Flood",
        .controls = &controls[0],
        .control_count = 1,
    };
    uint32_t id2 = 0;
    CHECK_EQ(tact_test_add_device(t, &hotplug, &id2), 0);
    CHECK_EQ(id2, 2);
    CHECK_EQ(tact_test_barrier(t, -1), 0);

    const size_t count = tact_drain(t, events, ARRAY_LEN(events));
    CHECK_EQ(count, TACTUS_RING_ORDINARY_LIMIT + 2);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_POINTER_BUTTON_LEFT, 1, 1));
    CHECK_U64(events[0].timestamp_ns, 50000);
    for (size_t i = 0; i < TACTUS_RING_ORDINARY_LIMIT - 1; ++i) {
        CHECK(expect_event(&events[1 + i], TACT_EVENT_AXIS, 0, 1, 2,
                           TACT_ROLE_WHEEL_Y, (int32_t)i, 2));
        CHECK_U64(events[1 + i].timestamp_ns, 60000);
    }
    CHECK(expect_event(&events[TACTUS_RING_ORDINARY_LIMIT],
                       TACT_EVENT_CONTROL,
                       TACT_EVENT_FLAG_SYNTHETIC, 1, 1,
                       TACT_ROLE_POINTER_BUTTON_LEFT, 0, 0));
    CHECK_U64(events[TACTUS_RING_ORDINARY_LIMIT].timestamp_ns, 51000);
    CHECK(expect_event(&events[TACTUS_RING_ORDINARY_LIMIT + 1],
                       TACT_EVENT_DEVICE_ADDED, 0, 2, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK_U64(events[TACTUS_RING_ORDINARY_LIMIT + 1].timestamp_ns, 51000);
    CHECK_U64(dropped_count(t), dropped);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    free(flood);
    tact_close(t);
    tactus_test_clock_clear();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Concurrent snapshot readers vs hotplug/input producer                    */
/* ------------------------------------------------------------------------- */

typedef struct stress_ctx {
    tact *t;
    _Atomic int done;
    _Atomic int failed;
} stress_ctx;

static void stress_worker_body(stress_ctx *ctx) {
    for (int i = 0; i < 120; ++i) {
        char device_name[64];
        char control_name[64];
        snprintf(device_name, sizeof device_name, "Stress Device %d", i);
        snprintf(control_name, sizeof control_name, "Stress Control %d", i);
        tactus_control_desc control = {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_GAMEPAD_SOUTH,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = control_name,
            .unit = "press",
        };
        tactus_device_desc desc = {
            .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
            .vendor_id = (uint32_t)i,
            .product_id = 0x55,
            .name = device_name,
            .controls = &control,
            .control_count = 1,
        };
        uint32_t id = 0;
        if (tact_test_add_device(ctx->t, &desc, &id) != 0 || id == 0) {
            atomic_store(&ctx->failed, 1);
            break;
        }
        tactus_frame_entry entry = {
            .control_id = 1,
            .value = (i & 1) ? 1 : 0,
            .flags = 0,
        };
        if (tact_test_submit_frame(ctx->t, id, 0, 0, &entry, 1) != 0) {
            atomic_store(&ctx->failed, 1);
            break;
        }
        if (tact_test_remove_device(ctx->t, id) != 0) {
            atomic_store(&ctx->failed, 1);
            break;
        }
    }
    atomic_store(&ctx->done, 1);
}

#ifndef _WIN32
static void *stress_worker_posix(void *arg) {
    stress_worker_body((stress_ctx *)arg);
    return NULL;
}
#else
static DWORD WINAPI stress_worker_win(LPVOID arg) {
    stress_worker_body((stress_ctx *)arg);
    return 0;
}
#endif

static void test_thread_yield(void) {
#ifdef _WIN32
    SwitchToThread();
#else
    sched_yield();
#endif
}

int test_concurrent_snapshots(void) {
    tact *t = new_captured_test();
    CHECK(t != NULL);

    stress_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.t = t;
    atomic_init(&ctx.done, 0);
    atomic_init(&ctx.failed, 0);

#ifdef _WIN32
    HANDLE worker = CreateThread(NULL, 0, stress_worker_win, &ctx, 0, NULL);
    CHECK(worker != NULL);
#else
    pthread_t worker;
    CHECK_EQ(pthread_create(&worker, NULL, stress_worker_posix, &ctx), 0);
#endif

    tact_event scratch[128];
    uint64_t loops = 0;
    do {
        tact_device_list *list = tact_load_devices(t);
        CHECK(list != NULL);
        for (uint32_t i = 0; i < list->count; ++i) {
            const tact_device_info *dev = &list->items[i];
            CHECK(dev->control_count == 1);
            CHECK(dev->name != NULL);
            CHECK(strncmp(dev->name, "Stress Device ",
                          strlen("Stress Device ")) == 0);
            CHECK(tact_find_device(list, dev->id) == dev);
            const tact_control_info *c = tact_find_control(dev, 1);
            CHECK(c != NULL);
            CHECK(c->name != NULL);
            CHECK(strncmp(c->name, "Stress Control ",
                          strlen("Stress Control ")) == 0);
            CHECK(c->unit && strcmp(c->unit, "press") == 0);
            CHECK(tact_find_control_by_role(
                      dev, TACT_ROLE_GAMEPAD_SOUTH) == c);
            CHECK(tact_find_control(dev, 2) == NULL);
        }
        tact_unload_devices(list);
        (void)tact_drain(t, scratch, ARRAY_LEN(scratch));
        ++loops;
        test_thread_yield();
    } while (!atomic_load(&ctx.done));

#ifdef _WIN32
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker);
#else
    pthread_join(worker, NULL);
#endif
    CHECK_EQ(atomic_load(&ctx.failed), 0);
    CHECK(loops > 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    tact_device_list *final_list = tact_load_devices(t);
    CHECK(final_list != NULL && final_list->count == 0);
    tact_unload_devices(final_list);
    CHECK_U64(dropped_count(t), 0);
    tact_close(t);
    return 0;
}
