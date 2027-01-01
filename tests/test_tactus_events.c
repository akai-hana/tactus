/* SPDX-License-Identifier: MPL-2.0 */
/* Contact, gesture, text, and output tests. */

#include "test_tactus_common.h"

int test_contacts_gestures_text_outputs(void) {
    tact *t = new_captured_test();
    CHECK(t != NULL);

    const tactus_output_desc outputs[] = {
        {
            .kind = TACT_OUTPUT_KIND_LED,
            .usage_page = 0x08,
            .usage = 2,
            .native_type = 1,
            .native_code = 1,
            .min_value = 0,
            .max_value = 1,
            .name = "Caps LED",
        },
        {
            .kind = TACT_OUTPUT_KIND_RUMBLE,
            .native_type = 2,
            .native_code = 2,
            .min_value = 0,
            .max_value = 65535,
            .name = "Rumble",
        },
        {
            .kind = TACT_OUTPUT_KIND_FEATURE_REPORT,
            .native_type = 3,
            .native_code = 3,
            .report_size = 4,
            .name = "Feature",
        },
        {
            .kind = TACT_OUTPUT_KIND_OUTPUT_REPORT,
            .native_type = 4,
            .native_code = 4,
            .report_size = 8,
            .name = "Report",
        },
    };
    const tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_TABLET,
        .vendor_id = 0x1234,
        .product_id = 0x5678,
        .bus = 3,
        .name = "Contact Device",
        .max_contacts = 2,
        .outputs = outputs,
        .output_count = (uint32_t)ARRAY_LEN(outputs),
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    tact_event events[32];
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));

    tact_device_list *list = tact_load_devices(t);
    CHECK(list && list->count == 1);
    const tact_device_info *dev = tact_find_device(list, id);
    CHECK(dev != NULL);
    CHECK_EQ(dev->max_contacts, 2);
    CHECK_EQ(dev->output_count, 4);
    CHECK(dev->outputs != NULL);
    CHECK_EQ(dev->outputs[0].kind, TACT_OUTPUT_KIND_LED);
    CHECK(dev->outputs[0].name &&
          strcmp(dev->outputs[0].name, "Caps LED") == 0);
    CHECK_EQ(dev->outputs[2].report_size, 4);
    CHECK_EQ(dev->outputs[3].kind, TACT_OUTPUT_KIND_OUTPUT_REPORT);
    tact_unload_devices(list);

    const tact_contact_event begin = {
        .contact_id = 7,
        .phase = TACT_CONTACT_PHASE_BEGIN,
        .tool = TACT_CONTACT_TOOL_PEN,
        .x = TACT_AXIS_FULL_SCALE / 2,
        .y = TACT_AXIS_FULL_SCALE + 1,
        .pressure = -5,
        .tilt_x = TACT_AXIS_FULL_SCALE + 1,
        .tilt_y = -TACT_AXIS_FULL_SCALE - 1,
    };
    tactus_test_clock_set(9000);
    CHECK_EQ(tact_test_submit_contact(t, id, 1234, &begin), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(events[0].type == TACT_EVENT_CONTACT);
    CHECK_EQ(events[0].flags, 0);
    CHECK_EQ(events[0].device_id, 1);
    CHECK_EQ(events[0].frame, 1);
    CHECK_U64(events[0].timestamp_ns, 1234);
    CHECK(tact_event_is_contact(&events[0]));
    CHECK_EQ(events[0].data.contact.contact_id, 7);
    CHECK_EQ(events[0].data.contact.phase, TACT_CONTACT_PHASE_BEGIN);
    CHECK_EQ(events[0].data.contact.tool, TACT_CONTACT_TOOL_PEN);
    CHECK_EQ(events[0].data.contact.x, TACT_AXIS_FULL_SCALE / 2);
    CHECK_EQ(events[0].data.contact.y, TACT_AXIS_FULL_SCALE);
    CHECK_EQ(events[0].data.contact.pressure, 0);
    CHECK_EQ(events[0].data.contact.tilt_x, TACT_AXIS_FULL_SCALE);
    CHECK_EQ(events[0].data.contact.tilt_y, -TACT_AXIS_FULL_SCALE);

    /* Unknown contacts cannot update; END closes, UPDATE is then ignored. */
    tact_contact_event unknown = begin;
    unknown.contact_id = 99;
    unknown.phase = TACT_CONTACT_PHASE_UPDATE;
    CHECK_EQ(tact_test_submit_contact(t, id, 0, &unknown), 0);
    tact_contact_event end = begin;
    end.phase = TACT_CONTACT_PHASE_END;
    CHECK_EQ(tact_test_submit_contact(t, id, 0, &end), 0);
    end.phase = TACT_CONTACT_PHASE_UPDATE;
    CHECK_EQ(tact_test_submit_contact(t, id, 0, &end), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK_EQ(events[0].data.contact.phase, TACT_CONTACT_PHASE_END);
    CHECK_EQ(events[0].frame, 2);

    const tact_gesture_event gesture = {
        .kind = TACT_GESTURE_PINCH,
        .phase = TACT_GESTURE_PHASE_UPDATE,
        .fingers = 2,
        .x = 100,
        .y = 200,
        .delta_x = -30,
        .delta_y = 40,
        .scale = TACT_AXIS_FULL_SCALE,
        .rotation = 45000,
    };
    CHECK_EQ(tact_test_submit_gesture(t, id, 2222, &gesture), 0);
    CHECK_EQ(tact_test_submit_text(t, id, 3333, 0x1F600u), 0);
    CHECK_EQ(tact_test_submit_text(t, id, 4444, 0xD800u), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 2);
    CHECK(events[0].type == TACT_EVENT_GESTURE);
    CHECK_EQ(events[0].value, TACT_GESTURE_PINCH);
    CHECK_EQ(events[0].data.gesture.fingers, 2);
    CHECK_EQ(events[0].data.gesture.rotation, 45000);
    CHECK(tact_event_is_gesture(&events[0]));
    CHECK_U64(events[0].timestamp_ns, 2222);
    CHECK(events[1].type == TACT_EVENT_TEXT);
    CHECK_EQ(events[1].value, 0);
    CHECK_EQ(events[1].data.codepoint, 0x1F600u);
    CHECK(tact_event_is_text(&events[1]));
    CHECK_U64(events[1].timestamp_ns, 3333);

    /* Outputs run on the input thread and are best-effort. */
    CHECK_EQ(tact_set_output(t, id, 1, 5), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_test_output_count(t), 1);
    {
        uint32_t od = 0, oo = 0, dur = 0;
        int32_t val = 0, high = 0;
        size_t rsize = 0;
        CHECK_EQ(tact_test_last_output(
                     t, &od, &oo, &val, &high, &dur, &rsize), 0);
        CHECK_EQ(od, id);
        CHECK_EQ(oo, 1);
        CHECK_EQ(val, 1);
        CHECK_EQ(dur, 0);
        CHECK_EQ(rsize, 0);
    }
    CHECK_EQ(tact_rumble(t, id, -5, 70000, 250), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    {
        uint32_t od = 0, oo = 0, dur = 0;
        int32_t val = 0, high = 0;
        size_t rsize = 0;
        CHECK_EQ(tact_test_last_output(
                     t, &od, &oo, &val, &high, &dur, &rsize), 0);
        CHECK_EQ(od, id);
        CHECK_EQ(val, 0);
        CHECK_EQ(high, 65535);
        CHECK_EQ(dur, 250);
    }
    const uint8_t report[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK_EQ(tact_send_output_report(t, id, 4, report, sizeof(report)), 0);
    CHECK_EQ(tact_send_output_report(t, id, 4, report, 3), -1);
    CHECK_EQ(tact_send_output_report(t, id, 1, report, 1), -1);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_test_output_count(t), 3);
    {
        size_t rsize = 0;
        CHECK_EQ(tact_test_last_output(
                     t, NULL, NULL, NULL, NULL, NULL, &rsize), 0);
        CHECK_EQ(rsize, 8);
    }

    /* Capture loss turns active contacts into synthetic cancels. */
    tact_contact_event second = begin;
    second.contact_id = 8;
    second.phase = TACT_CONTACT_PHASE_BEGIN;
    CHECK_EQ(tact_test_submit_contact(t, id, 0, &second), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK_EQ(tact_set_capture(t, 0, 0), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(events[0].type == TACT_EVENT_CONTACT);
    CHECK(events[0].flags == TACT_EVENT_FLAG_SYNTHETIC);
    CHECK_EQ(events[0].data.contact.contact_id, 8);
    CHECK_EQ(events[0].data.contact.phase, TACT_CONTACT_PHASE_CANCEL);


    tact_close(t);
    return 0;
}

int test_output_validation(void) {
    tact *t = new_captured_test();
    CHECK(t != NULL);
    const tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 0x1234,
        .product_id = 0x0001,
        .name = "No Outputs",
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    tact_event events[4];
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    const uint8_t report[2] = {1, 2};
    CHECK_EQ(tact_set_output(t, id, 1, 1), -1);
    CHECK_EQ(tact_rumble(t, id, 1, 1, 10), -1);
    CHECK_EQ(tact_send_output_report(t, id, 1, report, sizeof(report)), -1);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_test_output_count(t), 0);
    tact_close(t);
    return 0;
}
