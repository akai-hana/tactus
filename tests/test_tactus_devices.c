/* SPDX-License-Identifier: MPL-2.0 */
/* Registry snapshots, removal, deferred registration, and frame normalization tests. */

#include "test_tactus_common.h"

/* ------------------------------------------------------------------------- */
/* Registry, snapshots, topology events                                     */
/* ------------------------------------------------------------------------- */

int test_device_snapshots(void) {
    tact *t = new_test();
    CHECK(t != NULL);
    tactus_test_clock_set(1111);

    char dev_name[48] = "Snapshot Device";
    char n0[32] = "South";
    char n1[32] = "Lid";
    char n2[32] = "Hat";
    char n3[32] = "Mouse X";
    char n4[32] = "Stick X";
    char n5[32] = "Trigger";
    char n6[32] = "W Key";
    char n7[32] = "Wheel";
    char u0[24] = "press";
    char u1[24] = "switch";
    char u2[24] = "direction";
    char u3[24] = "counts";
    char u4[24] = "normalized";
    char u5[24] = "normalized";
    char u6[24] = "press";
    char u7[24] = "detents";

    tactus_control_desc controls[8] = {
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_GAMEPAD_SOUTH,
            .usage_page = 0x09,
            .usage = 1,
            .native_type = 1,
            .native_code = 0x130,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 1,
            .initial_valid = 1,
            .name = n0,
            .unit = u0,
        },
        {
            .kind = TACT_CONTROL_KIND_SWITCH,
            .role = TACT_ROLE_SWITCH_LID,
            .usage_page = 0x09,
            .usage = 2,
            .native_type = 2,
            .native_code = 7,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 1,
            .initial_valid = 1,
            .name = n1,
            .unit = u1,
        },
        {
            .kind = TACT_CONTROL_KIND_HAT,
            .role = TACT_ROLE_GAMEPAD_DPAD_UP,
            .usage_page = 0x01,
            .usage = 0x39,
            .native_type = 3,
            .native_code = 0x10,
            .min_value = 0,
            .max_value = 8,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = n2,
            .unit = u2,
        },
        {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_POINTER_X,
            .usage_page = 0x01,
            .usage = 0x30,
            .native_type = 4,
            .native_code = 0,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .initial_value = 12,
            .initial_valid = 0,
            .name = n3,
            .unit = u3,
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .flags = TACT_CONTROL_FLAG_BIPOLAR,
            .role = TACT_ROLE_GAMEPAD_LEFT_STICK_X,
            .usage_page = 0x01,
            .usage = 0x30,
            .native_type = 5,
            .native_code = 0,
            .min_value = -TACT_AXIS_FULL_SCALE,
            .max_value = TACT_AXIS_FULL_SCALE,
            .neutral_value = 0,
            .initial_value = TACT_AXIS_FULL_SCALE / 2,
            .initial_valid = 1,
            .name = n4,
            .unit = u4,
        },
        {
            .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
            .role = TACT_ROLE_GAMEPAD_RIGHT_TRIGGER,
            .usage_page = 0x01,
            .usage = 0x33,
            .native_type = 5,
            .native_code = 5,
            .min_value = 0,
            .max_value = TACT_AXIS_FULL_SCALE,
            .neutral_value = 0,
            .initial_value = 7,
            .initial_valid = 0,
            .name = n5,
            .unit = u5,
        },
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_KEY_W,
            .usage_page = 0x07,
            .usage = 0x1A,
            .native_type = 6,
            .native_code = 17,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 1,
            .name = n6,
            .unit = u6,
        },
        {
            .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
            .role = TACT_ROLE_WHEEL_Y,
            .usage_page = 0x01,
            .usage = 0x38,
            .native_type = 7,
            .native_code = 8,
            .min_value = INT32_MIN,
            .max_value = INT32_MAX,
            .neutral_value = 0,
            .initial_value = -3,
            .initial_valid = 1,
            .name = n7,
            .unit = u7,
        },
    };
    tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD |
                       TACT_DEVICE_CLASS_KEYBOARD |
                       TACT_DEVICE_CLASS_POINTER,
        .vendor_id = 0x1234,
        .product_id = 0x5678,
        .bus = 0x0003,
        .name = dev_name,
        .controls = controls,
        .control_count = (uint32_t)ARRAY_LEN(controls),
    };

    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tact_test_barrier(t, -1), 0);

    tact_event events[8];
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK_U64(events[0].timestamp_ns, 1111);

    /* Mutate all caller-owned memory after add: registry copies deeply. */
    memset(dev_name, 'X', sizeof(dev_name) - 1);
    memset(n0, 'Y', sizeof(n0) - 1);
    memset(u0, 'Z', sizeof(u0) - 1);
    memset(controls, 0x7F, sizeof(controls));
    memset(&desc, 0, sizeof(desc));

    tact_device_list *list = tact_load_devices(t);
    CHECK(list != NULL);
    CHECK_EQ(list->count, 1);
    CHECK(list->items != NULL);
    const tact_device_info *dev = tact_find_device(list, 1);
    CHECK(dev != NULL);
    CHECK_EQ(dev->id, 1);
    CHECK_EQ(dev->class_flags, TACT_DEVICE_CLASS_GAMEPAD |
                                   TACT_DEVICE_CLASS_KEYBOARD |
                                   TACT_DEVICE_CLASS_POINTER);
    CHECK_EQ(dev->vendor_id, 0x1234);
    CHECK_EQ(dev->product_id, 0x5678);
    CHECK_EQ(dev->bus, 3);
    CHECK_EQ(dev->control_count, 8);
    CHECK(dev->name != NULL);
    CHECK(strcmp(dev->name, "Snapshot Device") == 0);
    CHECK(dev->controls != NULL);
    CHECK(tact_find_device(list, 0) == NULL);
    CHECK(tact_find_device(list, 99) == NULL);
    CHECK(tact_find_device(NULL, 1) == NULL);

    const tact_control_info *c = tact_find_control(dev, 1);
    CHECK(c != NULL);
    CHECK_EQ(c->id, 1);
    CHECK_EQ(c->kind, TACT_CONTROL_KIND_BUTTON);
    CHECK_EQ(c->flags, TACT_CONTROL_FLAG_VALUE_VALID);
    CHECK_EQ(c->role, TACT_ROLE_GAMEPAD_SOUTH);
    CHECK_EQ(c->usage_page, 0x09);
    CHECK_EQ(c->usage, 1);
    CHECK_EQ(c->native_type, 1);
    CHECK_EQ(c->native_code, 0x130);
    CHECK_EQ(c->min_value, 0);
    CHECK_EQ(c->max_value, 1);
    CHECK_EQ(c->neutral_value, 0);
    CHECK_EQ(c->value, 1);
    CHECK(c->name && strcmp(c->name, "South") == 0);
    CHECK(c->unit && strcmp(c->unit, "press") == 0);

    c = tact_find_control(dev, 2);
    CHECK(c && c->kind == TACT_CONTROL_KIND_SWITCH);
    CHECK(c->flags == TACT_CONTROL_FLAG_VALUE_VALID);
    CHECK(c->role == TACT_ROLE_SWITCH_LID);
    CHECK(c->value == 1);
    CHECK(c->name && strcmp(c->name, "Lid") == 0);

    c = tact_find_control(dev, 3);
    CHECK(c && c->kind == TACT_CONTROL_KIND_HAT);
    CHECK(c->flags == 0);
    CHECK(c->role == TACT_ROLE_GAMEPAD_DPAD_UP);
    CHECK(c->min_value == 0 && c->max_value == 8);
    CHECK(c->name && strcmp(c->name, "Hat") == 0);

    c = tact_find_control(dev, 4);
    CHECK(c && c->kind == TACT_CONTROL_KIND_RELATIVE_AXIS);
    CHECK(c->flags == 0);
    CHECK(c->role == TACT_ROLE_POINTER_X);
    CHECK(c->min_value == INT32_MIN && c->max_value == INT32_MAX);
    CHECK(c->value == 12);
    CHECK(c->name && strcmp(c->name, "Mouse X") == 0);
    CHECK(c->unit && strcmp(c->unit, "counts") == 0);

    c = tact_find_control(dev, 5);
    CHECK(c && c->kind == TACT_CONTROL_KIND_ABSOLUTE_AXIS);
    CHECK(c->flags ==
          (TACT_CONTROL_FLAG_BIPOLAR | TACT_CONTROL_FLAG_VALUE_VALID));
    CHECK(c->role == TACT_ROLE_GAMEPAD_LEFT_STICK_X);
    CHECK(c->min_value == -TACT_AXIS_FULL_SCALE);
    CHECK(c->max_value == TACT_AXIS_FULL_SCALE);
    CHECK(c->value == TACT_AXIS_FULL_SCALE / 2);
    CHECK(c->name && strcmp(c->name, "Stick X") == 0);
    CHECK(c->unit && strcmp(c->unit, "normalized") == 0);

    c = tact_find_control(dev, 6);
    CHECK(c && c->kind == TACT_CONTROL_KIND_ABSOLUTE_AXIS);
    CHECK(c->flags == 0);
    CHECK(c->role == TACT_ROLE_GAMEPAD_RIGHT_TRIGGER);
    CHECK(c->value == 7);
    CHECK(c->name && strcmp(c->name, "Trigger") == 0);

    c = tact_find_control(dev, 7);
    CHECK(c && c->role == TACT_ROLE_KEY_W);
    CHECK(c->flags == TACT_CONTROL_FLAG_VALUE_VALID);
    CHECK(c->value == 0);
    CHECK(c->name && strcmp(c->name, "W Key") == 0);

    c = tact_find_control(dev, 8);
    CHECK(c && c->role == TACT_ROLE_WHEEL_Y);
    CHECK(c->flags == TACT_CONTROL_FLAG_VALUE_VALID);
    CHECK(c->value == -3);
    CHECK(c->name && strcmp(c->name, "Wheel") == 0);
    CHECK(c->unit && strcmp(c->unit, "detents") == 0);

    CHECK(tact_find_control(dev, 0) == NULL);
    CHECK(tact_find_control(dev, 9) == NULL);
    CHECK(tact_find_control(NULL, 1) == NULL);
    CHECK(tact_find_control_by_role(dev, TACT_ROLE_GAMEPAD_SOUTH) ==
          &dev->controls[0]);
    CHECK(tact_find_control_by_role(dev, TACT_ROLE_GAMEPAD_LEFT_STICK_X) ==
          &dev->controls[4]);
    CHECK(tact_find_control_by_role(dev, TACT_ROLE_SWITCH_LID) ==
          &dev->controls[1]);
    CHECK(tact_find_control_by_role(dev, TACT_ROLE_MEDIA_MUTE) == NULL);
    CHECK(tact_find_control_by_role(NULL, TACT_ROLE_KEY_W) == NULL);

    /* An empty-control device still appears in snapshots. */
    tactus_device_desc empty_desc = {
        .class_flags = TACT_DEVICE_CLASS_OTHER,
        .name = "Empty Device",
    };
    uint32_t id2 = 0;
    CHECK_EQ(tact_test_add_device(t, &empty_desc, &id2), 0);
    CHECK_EQ(id2, 2);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 2, 0,
                       TACT_ROLE_NONE, 0, 0));
    tact_device_list *two = tact_load_devices(t);
    CHECK(two && two->count == 2 && two->items != NULL);
    CHECK(two->items[0].id == 1 && two->items[1].id == 2);
    CHECK(two->items[1].control_count == 0);
    CHECK(two->items[1].controls == NULL);
    CHECK(two->items[1].name &&
          strcmp(two->items[1].name, "Empty Device") == 0);
    CHECK(tact_find_control(&two->items[1], 1) == NULL);

    /* Removing device 1 leaves the previously loaded snapshot untouched. */
    CHECK_EQ(tact_test_remove_device(t, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_REMOVED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK(strcmp(list->items[0].name, "Snapshot Device") == 0);
    CHECK(list->items[0].controls[0].name &&
          strcmp(list->items[0].controls[0].name, "South") == 0);
    tact_unload_devices(two);

    tact_device_list *after_remove = tact_load_devices(t);
    CHECK(after_remove && after_remove->count == 1);
    CHECK(tact_find_device(after_remove, 1) == NULL);
    CHECK(tact_find_device(after_remove, 2) != NULL);

    /* IDs are monotonic and never reused after removal. */
    uint32_t id3 = 0;
    CHECK_EQ(tact_test_add_device(t, &empty_desc, &id3), 0);
    CHECK(id3 > id2);
    CHECK_EQ(id3, 3);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 3, 0,
                       TACT_ROLE_NONE, 0, 0));

    tact_device_list *owned = tact_load_devices(t);
    CHECK(owned && owned->count == 2);
    tact_close(t);
    CHECK(strcmp(list->items[0].name, "Snapshot Device") == 0);
    CHECK(strcmp(owned->items[1].name, "Empty Device") == 0);
    tact_unload_devices(list);
    tact_unload_devices(after_remove);
    tact_unload_devices(owned);
    tactus_test_clock_clear();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Removal rules and synthetic neutralization                               */
/* ------------------------------------------------------------------------- */

static tactus_control_desc removal_controls[8];
static tactus_device_desc removal_device_desc;

static void init_removal_descriptor(void) {
    removal_controls[0] = (tactus_control_desc){
        .kind = TACT_CONTROL_KIND_BUTTON,
        .role = TACT_ROLE_GAMEPAD_SOUTH,
        .min_value = 0,
        .max_value = 1,
        .neutral_value = 0,
        .initial_value = 1,
        .initial_valid = 1,
        .name = "held button",
    };
    removal_controls[1] = (tactus_control_desc){
        .kind = TACT_CONTROL_KIND_SWITCH,
        .role = TACT_ROLE_SWITCH_LID,
        .min_value = 0,
        .max_value = 1,
        .neutral_value = 0,
        .initial_value = 1,
        .initial_valid = 1,
        .name = "switch",
    };
    removal_controls[2] = (tactus_control_desc){
        .kind = TACT_CONTROL_KIND_HAT,
        .role = TACT_ROLE_GAMEPAD_DPAD_UP,
        .min_value = 0,
        .max_value = 8,
        .neutral_value = 0,
        .initial_value = 5,
        .initial_valid = 1,
        .name = "hat",
    };
    removal_controls[3] = (tactus_control_desc){
        .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
        .flags = TACT_CONTROL_FLAG_BIPOLAR,
        .role = TACT_ROLE_GAMEPAD_LEFT_STICK_X,
        .min_value = -1000,
        .max_value = 1000,
        .neutral_value = -100,
        .initial_value = 250,
        .initial_valid = 1,
        .name = "axis",
    };
    removal_controls[4] = (tactus_control_desc){
        .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
        .role = TACT_ROLE_POINTER_X,
        .min_value = INT32_MIN,
        .max_value = INT32_MAX,
        .neutral_value = 0,
        .initial_value = 99,
        .initial_valid = 1,
        .name = "relative",
    };
    removal_controls[5] = (tactus_control_desc){
        .kind = TACT_CONTROL_KIND_BUTTON,
        .role = TACT_ROLE_POINTER_BUTTON_LEFT,
        .min_value = 0,
        .max_value = 1,
        .neutral_value = 0,
        .initial_value = 0,
        .initial_valid = 1,
        .name = "neutral button",
    };
    removal_controls[6] = (tactus_control_desc){
        .kind = TACT_CONTROL_KIND_BUTTON,
        .role = TACT_ROLE_KEY_W,
        .min_value = 0,
        .max_value = 1,
        .neutral_value = 0,
        .initial_value = 1,
        .initial_valid = 0,
        .name = "invalid value button",
    };
    removal_controls[7] = (tactus_control_desc){
        .kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS,
        .role = TACT_ROLE_GAMEPAD_RIGHT_TRIGGER,
        .min_value = 0,
        .max_value = TACT_AXIS_FULL_SCALE,
        .neutral_value = 0,
        .initial_value = 1,
        .initial_valid = 1,
        .name = "trigger",
    };
    removal_device_desc = (tactus_device_desc){
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD | TACT_DEVICE_CLASS_POINTER,
        .name = "Removal Device",
        .controls = removal_controls,
        .control_count = (uint32_t)ARRAY_LEN(removal_controls),
    };
}

int test_removal_rules(void) {
    init_removal_descriptor();

    /* Removing while inactive emits only topology; no synthetic values. */
    tact *inactive = new_test();
    CHECK(inactive != NULL);
    uint32_t inactive_id = 0;
    CHECK_EQ(tact_test_add_device(inactive, &removal_device_desc, &inactive_id),
             0);
    CHECK_EQ(tact_test_barrier(inactive, -1), 0);
    tact_event events[16];
    CHECK_EQ(tact_drain(inactive, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, inactive_id, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK_EQ(tact_test_remove_device(inactive, inactive_id), 0);
    CHECK_EQ(tact_test_barrier(inactive, -1), 0);
    CHECK_EQ(tact_drain(inactive, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_REMOVED, 0,
                       inactive_id, 0, TACT_ROLE_NONE, 0, 0));
    CHECK_EQ(tact_test_remove_device(inactive, inactive_id), -1);
    CHECK_EQ(tact_test_remove_device(inactive, 0), -1);
    CHECK_EQ(tact_test_add_device(inactive, NULL, NULL), -1);
    tactus_device_desc bad_desc = {
        .name = "bad",
        .controls = NULL,
        .control_count = 1,
    };
    CHECK_EQ(tact_test_add_device(inactive, &bad_desc, NULL), -1);
    CHECK_EQ(tact_test_set_resync(inactive, inactive_id, NULL, 0), -1);
    CHECK_EQ(tact_test_set_resync(inactive, 0, NULL, 0), -1);
    CHECK_EQ(tact_test_submit_frame(inactive, 0, 0, 0, NULL, 0), -1);
    CHECK_EQ(tact_test_submit_frame(inactive, 1, 0, 0, NULL, 1), -1);
    CHECK_EQ(tact_test_barrier(NULL, -1), -1);
    tact_close(inactive);

    /* Removing while captured neutralizes eligible controls first. */
    tact *active = new_test();
    CHECK(active != NULL);
    tactus_test_clock_set(2000);
    CHECK_EQ(tact_set_capture(active, 1, 1), 0);
    CHECK_EQ(tact_test_barrier(active, -1), 0);

    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(active, &removal_device_desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tact_test_barrier(active, -1), 0);
    CHECK_EQ(tact_drain(active, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK_U64(events[0].timestamp_ns, 2000);

    tactus_test_clock_set(2500);
    CHECK_EQ(tact_test_remove_device(active, id), 0);
    CHECK_EQ(tact_test_barrier(active, -1), 0);
    const size_t count = tact_drain(active, events, ARRAY_LEN(events));
    CHECK_EQ(count, 5);
    const uint32_t syn = TACT_EVENT_FLAG_SYNTHETIC;
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, syn, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 0, 0));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, syn, 1, 3,
                       TACT_ROLE_GAMEPAD_DPAD_UP, 0, 0));
    CHECK(expect_event(&events[2], TACT_EVENT_AXIS, syn, 1, 4,
                       TACT_ROLE_GAMEPAD_LEFT_STICK_X, -100, 0));
    CHECK(expect_event(&events[3], TACT_EVENT_AXIS, syn, 1, 8,
                       TACT_ROLE_GAMEPAD_RIGHT_TRIGGER, 0, 0));
    CHECK(expect_event(&events[4], TACT_EVENT_DEVICE_REMOVED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK_U64(events[0].timestamp_ns, 2500);
    CHECK_U64(events[3].timestamp_ns, 2500);
    CHECK_U64(events[4].timestamp_ns, 2500);

    tact_device_list *list = tact_load_devices(active);
    CHECK(list != NULL && list->count == 0 && list->items == NULL);
    tact_unload_devices(list);
    tact_close(active);
    tactus_test_clock_clear();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Frame submission, normalization, per-device frame sequences              */
/* ------------------------------------------------------------------------- */

int test_deferred_registration(void) {
    tact *t = open_backend(TACT_BACKEND_NONE);
    CHECK(t != NULL);
    tact_event events[8];
    const tactus_control_desc control = {
        .kind = TACT_CONTROL_KIND_BUTTON,
        .role = TACT_ROLE_GAMEPAD_SOUTH,
        .min_value = 0,
        .max_value = 1,
        .neutral_value = 0,
        .name = "button",
    };
    const tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .name = "Deferred",
        .controls = &control,
        .control_count = 1,
    };

    tactus_device_token *first =
        tactus_core_register_device_deferred(t, &desc);
    CHECK(first != NULL);
    tact_device_list *list = tact_load_devices(t);
    CHECK(list != NULL && list->count == 1);
    CHECK(list->items[0].id == tactus_core_device_id(first));
    tact_unload_devices(list);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    tactus_core_publish_device_added(t, first);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0,
                       tactus_core_device_id(first), 0, TACT_ROLE_NONE, 0, 0));

    tactus_device_token *second =
        tactus_core_register_device_deferred(t, &desc);
    CHECK(second != NULL);
    CHECK(tactus_core_device_id(second) != tactus_core_device_id(first));
    list = tact_load_devices(t);
    CHECK(list != NULL && list->count == 2);
    tact_unload_devices(list);
    CHECK_EQ(tactus_core_discard_device(t, second), 0);
    CHECK_EQ(tactus_core_discard_device(t, NULL), -1);
    list = tact_load_devices(t);
    CHECK(list != NULL && list->count == 1);
    tact_unload_devices(list);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    const uint32_t first_id = tactus_core_device_id(first);
    CHECK_EQ(tactus_core_unregister_device(t, first), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_REMOVED, 0,
                       first_id, 0, TACT_ROLE_NONE, 0, 0));
    tact_close(t);
    return 0;
}
