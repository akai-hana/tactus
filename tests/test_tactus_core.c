/* SPDX-License-Identifier: MPL-2.0 */
/* Constants, HID/axis helpers, clock/selection, timestamps, ring, and stress tests. */

#include "test_tactus_common.h"

/* ------------------------------------------------------------------------- */
/* Constants, helpers, clock, selection                                      */
/* ------------------------------------------------------------------------- */

int test_constants_and_helpers(void) {
    CHECK_EQ(TACT_VERSION_MAJOR, 3);
    CHECK_EQ(TACT_VERSION_MINOR, 0);
    CHECK_EQ(TACT_VERSION_PATCH, 0);
    CHECK(strcmp(TACT_VERSION_STRING, "3.0.0") == 0);

    CHECK_EQ(TACT_BACKEND_NONE, 0);
    CHECK_EQ(TACT_BACKEND_AUTO, 1);
    CHECK_EQ(TACT_BACKEND_X11_XI2, 2);
    CHECK_EQ(TACT_BACKEND_EVDEV, 3);
    CHECK_EQ(TACT_BACKEND_WIN32, 4);
    CHECK_EQ(TACT_BACKEND_MACOS_HID, 5);
    CHECK_EQ(TACT_BACKEND_TEST, 6);
    CHECK_EQ(TACT_BACKEND_WAYLAND, 7);
    CHECK_EQ(TACT_BACKEND_CUSTOM, 8);
    CHECK_EQ(TACT_EVENT_DEVICE_ADDED, 1);
    CHECK_EQ(TACT_EVENT_DEVICE_REMOVED, 2);
    CHECK_EQ(TACT_EVENT_CONTROL, 3);
    CHECK_EQ(TACT_EVENT_AXIS, 4);
    CHECK_EQ(TACT_EVENT_CONTACT, 5);
    CHECK_EQ(TACT_EVENT_GESTURE, 6);
    CHECK_EQ(TACT_EVENT_TEXT, 7);
    CHECK_EQ(TACT_FEATURE_HOTPLUG, 1u << 0);
    CHECK_EQ(TACT_FEATURE_STATE_QUERY, 1u << 1);
    CHECK_EQ(TACT_FEATURE_CONTACTS, 1u << 2);
    CHECK_EQ(TACT_FEATURE_GESTURES, 1u << 3);
    CHECK_EQ(TACT_FEATURE_TEXT, 1u << 4);
    CHECK_EQ(TACT_FEATURE_OUTPUT, 1u << 5);
    CHECK_EQ(TACT_CONTACT_PHASE_BEGIN, 1);
    CHECK_EQ(TACT_CONTACT_PHASE_UPDATE, 2);
    CHECK_EQ(TACT_CONTACT_PHASE_END, 3);
    CHECK_EQ(TACT_CONTACT_PHASE_CANCEL, 4);
    CHECK_EQ(TACT_CONTACT_TOOL_UNKNOWN, 0);
    CHECK_EQ(TACT_CONTACT_TOOL_FINGER, 1);
    CHECK_EQ(TACT_CONTACT_TOOL_PEN, 2);
    CHECK_EQ(TACT_CONTACT_TOOL_ERASER, 3);
    CHECK_EQ(TACT_CONTACT_TOOL_PALM, 4);
    CHECK_EQ(TACT_GESTURE_NONE, 0);
    CHECK_EQ(TACT_GESTURE_TAP, 1);
    CHECK_EQ(TACT_GESTURE_DOUBLE_TAP, 2);
    CHECK_EQ(TACT_GESTURE_HOLD, 3);
    CHECK_EQ(TACT_GESTURE_SWIPE, 4);
    CHECK_EQ(TACT_GESTURE_PINCH, 5);
    CHECK_EQ(TACT_GESTURE_ROTATE, 6);
    CHECK_EQ(TACT_GESTURE_PHASE_BEGIN, 1);
    CHECK_EQ(TACT_GESTURE_PHASE_UPDATE, 2);
    CHECK_EQ(TACT_GESTURE_PHASE_END, 3);
    CHECK_EQ(TACT_GESTURE_PHASE_CANCEL, 4);
    CHECK_EQ(TACT_OUTPUT_KIND_NONE, 0);
    CHECK_EQ(TACT_OUTPUT_KIND_RUMBLE, 1);
    CHECK_EQ(TACT_OUTPUT_KIND_LED, 2);
    CHECK_EQ(TACT_OUTPUT_KIND_FEATURE_REPORT, 3);
    CHECK_EQ(TACT_OUTPUT_KIND_OUTPUT_REPORT, 4);
    CHECK_EQ(TACT_EVENT_FLAG_SYNTHETIC, 1u << 0);
    CHECK_EQ(TACT_EVENT_FLAG_RESYNC, 1u << 1);
    CHECK_EQ(TACT_DEVICE_CLASS_KEYBOARD, 1u << 0);
    CHECK_EQ(TACT_DEVICE_CLASS_POINTER, 1u << 1);
    CHECK_EQ(TACT_DEVICE_CLASS_GAMEPAD, 1u << 2);
    CHECK_EQ(TACT_DEVICE_CLASS_JOYSTICK, 1u << 3);
    CHECK_EQ(TACT_DEVICE_CLASS_MULTI_AXIS, 1u << 4);
    CHECK_EQ(TACT_DEVICE_CLASS_TABLET, 1u << 5);
    CHECK_EQ(TACT_DEVICE_CLASS_MEDIA, 1u << 6);
    CHECK_EQ(TACT_DEVICE_CLASS_SWITCH, 1u << 7);
    CHECK_EQ(TACT_DEVICE_CLASS_OTHER, 1u << 8);
    CHECK_EQ(TACT_CONTROL_KIND_BUTTON, 1);
    CHECK_EQ(TACT_CONTROL_KIND_SWITCH, 2);
    CHECK_EQ(TACT_CONTROL_KIND_HAT, 3);
    CHECK_EQ(TACT_CONTROL_KIND_RELATIVE_AXIS, 4);
    CHECK_EQ(TACT_CONTROL_KIND_ABSOLUTE_AXIS, 5);
    CHECK_EQ(TACT_CONTROL_FLAG_VALUE_VALID, 1u << 0);
    CHECK_EQ(TACT_CONTROL_FLAG_BIPOLAR, 1u << 1);
    CHECK_EQ(TACT_AXIS_FULL_SCALE, 1 << 30);
    CHECK_EQ(TACTUS_RING_CAPACITY, 2048u);
    CHECK_EQ(TACTUS_RING_RESERVE, 512u);
    CHECK_EQ(TACTUS_RING_ORDINARY_LIMIT, 1536u);

    CHECK_EQ(TACT_ROLE_NONE, 0);
    CHECK(TACT_ROLE_POINTER_BUTTON_LEFT < TACT_ROLE_KEY_A);
    CHECK(TACT_ROLE_KEY_Z < TACT_ROLE_GAMEPAD_SOUTH);
    CHECK(TACT_ROLE_GAMEPAD_HOME < TACT_ROLE_JOYSTICK_X);
    CHECK(TACT_ROLE_JOYSTICK_WHEEL < TACT_ROLE_MEDIA_PLAY_PAUSE);
    CHECK(TACT_ROLE_MEDIA_MUTE < TACT_ROLE_SWITCH_LID);

    tact_event e = {0};
    CHECK(!tact_event_is_device_added(NULL));
    CHECK(!tact_event_is_device_removed(NULL));
    CHECK(!tact_event_is_control(NULL));
    CHECK(!tact_event_is_axis(NULL));
    CHECK(!tact_event_is_synthetic(NULL));
    CHECK(!tact_event_is_resync(NULL));
    CHECK(!tact_event_is_contact(NULL));
    CHECK(!tact_event_is_gesture(NULL));
    CHECK(!tact_event_is_text(NULL));

    e.type = TACT_EVENT_DEVICE_ADDED;
    CHECK(tact_event_is_device_added(&e));
    CHECK(!tact_event_is_device_removed(&e));
    e.type = TACT_EVENT_DEVICE_REMOVED;
    CHECK(tact_event_is_device_removed(&e));
    e.type = TACT_EVENT_CONTROL;
    CHECK(tact_event_is_control(&e));
    CHECK(!tact_event_is_axis(&e));
    e.type = TACT_EVENT_AXIS;
    CHECK(tact_event_is_axis(&e));
    CHECK(!tact_event_is_contact(&e));
    e.type = TACT_EVENT_CONTACT;
    CHECK(tact_event_is_contact(&e));
    CHECK(!tact_event_is_gesture(&e));
    e.type = TACT_EVENT_GESTURE;
    CHECK(tact_event_is_gesture(&e));
    CHECK(!tact_event_is_text(&e));
    e.type = TACT_EVENT_TEXT;
    CHECK(tact_event_is_text(&e));
    e.flags = TACT_EVENT_FLAG_SYNTHETIC;
    CHECK(tact_event_is_synthetic(&e));
    CHECK(!tact_event_is_resync(&e));
    e.flags = TACT_EVENT_FLAG_RESYNC;
    CHECK(!tact_event_is_synthetic(&e));
    CHECK(tact_event_is_resync(&e));
    e.flags = TACT_EVENT_FLAG_SYNTHETIC | TACT_EVENT_FLAG_RESYNC;
    CHECK(tact_event_is_synthetic(&e));
    CHECK(tact_event_is_resync(&e));

    return 0;
}

int test_normalize_axis(void) {
    int32_t out = 12345;
    CHECK(!tactus_normalize_axis(0, 0, 10, 0, 100, NULL));
    CHECK(!tactus_normalize_axis(0, 10, 10, 0, 100, &out));
    CHECK_EQ(out, 12345);
    CHECK(!tactus_normalize_axis(0, 10, 0, 0, 100, &out));
    CHECK_EQ(out, 12345);
    CHECK(!tactus_normalize_axis(0, 0, 10, 50, 50, &out));
    CHECK_EQ(out, 12345);
    CHECK(!tactus_normalize_axis(0, 0, 10, 50, 0, &out));
    CHECK_EQ(out, 12345);

    CHECK(tactus_normalize_axis(0, 0, 100, 0, 1000, &out));
    CHECK_EQ(out, 0);
    CHECK(tactus_normalize_axis(100, 0, 100, 0, 1000, &out));
    CHECK_EQ(out, 1000);
    CHECK(tactus_normalize_axis(50, 0, 100, 0, 1000, &out));
    CHECK_EQ(out, 500);
    CHECK(tactus_normalize_axis(-50, 0, 100, 0, 1000, &out));
    CHECK_EQ(out, 0);
    CHECK(tactus_normalize_axis(150, 0, 100, 0, 1000, &out));
    CHECK_EQ(out, 1000);

    /* Asymmetric range linear mapping, including clamped raw values. */
    CHECK(tactus_normalize_axis(-100, -100, 300, -1000, 1000, &out));
    CHECK_EQ(out, -1000);
    CHECK(tactus_normalize_axis(0, -100, 300, -1000, 1000, &out));
    CHECK_EQ(out, -500);
    CHECK(tactus_normalize_axis(100, -100, 300, -1000, 1000, &out));
    CHECK_EQ(out, 0);
    CHECK(tactus_normalize_axis(300, -100, 300, -1000, 1000, &out));
    CHECK_EQ(out, 1000);
    CHECK(tactus_normalize_axis(-500, -100, 300, -1000, 1000, &out));
    CHECK_EQ(out, -1000);
    CHECK(tactus_normalize_axis(900, -100, 300, -1000, 1000, &out));
    CHECK_EQ(out, 1000);

    /* Nearest rounding, with exact ties toward +infinity. */
    CHECK(tactus_normalize_axis(1, 0, 2, 0, 1, &out));
    CHECK_EQ(out, 1);
    CHECK(tactus_normalize_axis(1, 0, 2, -10, -9, &out));
    CHECK_EQ(out, -9);
    CHECK(tactus_normalize_axis(1, 0, 3, 0, 2, &out));
    CHECK_EQ(out, 1);
    CHECK(tactus_normalize_axis(2, 0, 3, 0, 2, &out));
    CHECK_EQ(out, 1);

    /* Full int32 ranges fit exactly in unsigned 64-bit intermediate math. */
    CHECK(tactus_normalize_axis(INT32_MIN, INT32_MIN, INT32_MAX,
                                INT32_MIN, INT32_MAX, &out));
    CHECK_EQ(out, INT32_MIN);
    CHECK(tactus_normalize_axis(0, INT32_MIN, INT32_MAX,
                                INT32_MIN, INT32_MAX, &out));
    CHECK_EQ(out, 0);
    CHECK(tactus_normalize_axis(INT32_MAX, INT32_MIN, INT32_MAX,
                                INT32_MIN, INT32_MAX, &out));
    CHECK_EQ(out, INT32_MAX);
    CHECK(tactus_normalize_axis(1, 0, 2, INT32_MIN, INT32_MAX, &out));
    CHECK_EQ(out, 0);
    CHECK(tactus_normalize_axis(0, 0, 2, -1000, 1000, &out));
    CHECK_EQ(out, -1000);
    CHECK(tactus_normalize_axis(2, 0, 2, -1000, 1000, &out));
    CHECK_EQ(out, 1000);
    return 0;
}

int test_hid_helpers(void) {
    /* Synthetic report bytes: HID fields are packed little-endian by bit. */
    const uint8_t report[4] = { 0xAD, 0xBC, 0x5A, 0x3C };
    uint32_t bits = 0;
    CHECK(tactus_hid_extract_bits(report, sizeof(report), 0, 4, &bits));
    CHECK_U64(bits, 0xDu);
    CHECK(tactus_hid_extract_bits(report, sizeof(report), 4, 8, &bits));
    CHECK_U64(bits, 0xCAu);
    CHECK(tactus_hid_extract_bits(report, sizeof(report), 4, 12, &bits));
    CHECK_U64(bits, 0xBCAu);
    CHECK(tactus_hid_extract_bits(report, sizeof(report), 12, 8, &bits));
    CHECK_U64(bits, 0xABu);
    CHECK(tactus_hid_extract_bits(report, sizeof(report), 0, 32, &bits));
    CHECK_U64(bits, 0x3C5ABCADu);

    /* Malformed widths/offsets and arithmetic overflow are rejected. */
    CHECK(!tactus_hid_extract_bits(NULL, sizeof(report), 0, 8, &bits));
    CHECK(!tactus_hid_extract_bits(report, sizeof(report), 0, 8, NULL));
    CHECK(!tactus_hid_extract_bits(report, sizeof(report), 0, 0, &bits));
    CHECK(!tactus_hid_extract_bits(report, sizeof(report), 0, 33, &bits));
    CHECK(!tactus_hid_extract_bits(report, 0, 0, 1, &bits));
    CHECK(!tactus_hid_extract_bits(report, sizeof(report), 31, 2, &bits));
    CHECK(!tactus_hid_extract_bits(report, sizeof(report), SIZE_MAX, 2, &bits));
    CHECK(!tactus_hid_extract_bits(report, SIZE_MAX, 0, 8, &bits));

    int32_t out = 0x5A5A5A5A;
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_BUTTON, 0, 1, 0, 1, 1, 1, &out));
    CHECK_EQ(out, 1);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_BUTTON, 0, 1, 0, 1, 1, 0, &out));
    CHECK_EQ(out, 0);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_BUTTON, 0, 255, 0, 1, 8, 255, &out));
    CHECK_EQ(out, 1);

    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_HAT, 0, 7, 1, 8, 3, 0, &out));
    CHECK_EQ(out, 1);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_HAT, 0, 7, 1, 8, 3, 3, &out));
    CHECK_EQ(out, 4);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_HAT, 0, 7, 1, 8, 3, 7, &out));
    CHECK_EQ(out, 8);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_HAT, 0, 7, 1, 8, 3, 15, &out));
    CHECK_EQ(out, 8);

    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_ABSOLUTE_AXIS, 0, 100, 0, 1000, 7, 50, &out));
    CHECK_EQ(out, 500);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_ABSOLUTE_AXIS, 0, 100, 0, 1000, 7, 200, &out));
    CHECK_EQ(out, 1000);
    /* Negative logical bounds select two's-complement sign extension. */
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_ABSOLUTE_AXIS, -127, 127, -127, 127, 8,
        0xFFu, &out));
    CHECK_EQ(out, -1);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_ABSOLUTE_AXIS, -127, 127, -127, 127, 8,
        0x80u, &out));
    CHECK_EQ(out, -127);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_ABSOLUTE_AXIS, -2048, 2047, -2048, 2047, 12,
        0xFFFu, &out));
    CHECK_EQ(out, -1);

    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_RELATIVE_AXIS, 0, 1, 0, 0, 32,
        0xFFFFFFFFu, &out));
    CHECK_EQ(out, INT32_MAX);
    CHECK(tactus_hid_decode_value(
        TACT_CONTROL_KIND_RELATIVE_AXIS, -1, 1, 0, 0, 32,
        0xFFFFFFFFu, &out));
    CHECK_EQ(out, -1);

    /* Invalid kinds, ranges, and signed-field widths fail without writing. */
    out = 0x5A5A5A5A;
    CHECK(!tactus_hid_decode_value(
        TACT_CONTROL_KIND_BUTTON, 1, 1, 0, 1, 1, 0, &out));
    CHECK_EQ(out, 0x5A5A5A5A);
    CHECK(!tactus_hid_decode_value(
        TACT_CONTROL_KIND_ABSOLUTE_AXIS, -127, 127, 0, 1000, 0,
        0, &out));
    CHECK(!tactus_hid_decode_value(
        TACT_CONTROL_KIND_ABSOLUTE_AXIS, -127, 127, 0, 1000, 33,
        0, &out));
    CHECK(!tactus_hid_decode_value(
        TACT_CONTROL_KIND_SWITCH, 0, 1, 0, 1, 1, 1, &out));
    CHECK(!tactus_hid_decode_value(
        TACT_CONTROL_KIND_BUTTON, 0, 1, 0, 1, 1, 1, NULL));
    CHECK_EQ(out, 0x5A5A5A5A);
    return 0;
}

int test_hid_usage_mapping(void) {
    struct usage_role {
        uint32_t usage;
        tact_control_role role;
    };
    const struct usage_role keys[] = {
        {0x04, TACT_ROLE_KEY_A},
        {0x1D, TACT_ROLE_KEY_Z},
        {0x1E, TACT_ROLE_KEY_1},
        {0x27, TACT_ROLE_KEY_0},
        {0x28, TACT_ROLE_KEY_ENTER},
        {0x29, TACT_ROLE_KEY_ESCAPE},
        {0x2A, TACT_ROLE_KEY_BACKSPACE},
        {0x2B, TACT_ROLE_KEY_TAB},
        {0x2C, TACT_ROLE_KEY_SPACE},
        {0x2D, TACT_ROLE_KEY_MINUS},
        {0x2E, TACT_ROLE_KEY_EQUAL},
        {0x2F, TACT_ROLE_KEY_LEFT_BRACKET},
        {0x30, TACT_ROLE_KEY_RIGHT_BRACKET},
        {0x31, TACT_ROLE_KEY_BACKSLASH},
        {0x33, TACT_ROLE_KEY_SEMICOLON},
        {0x34, TACT_ROLE_KEY_APOSTROPHE},
        {0x35, TACT_ROLE_KEY_GRAVE},
        {0x36, TACT_ROLE_KEY_COMMA},
        {0x37, TACT_ROLE_KEY_PERIOD},
        {0x38, TACT_ROLE_KEY_SLASH},
        {0x39, TACT_ROLE_KEY_CAPS_LOCK},
        {0x3A, TACT_ROLE_KEY_F1},
        {0x45, TACT_ROLE_KEY_F12},
        {0x46, TACT_ROLE_KEY_PRINT_SCREEN},
        {0x47, TACT_ROLE_KEY_SCROLL_LOCK},
        {0x48, TACT_ROLE_KEY_PAUSE},
        {0x49, TACT_ROLE_KEY_INSERT},
        {0x4A, TACT_ROLE_KEY_HOME},
        {0x4B, TACT_ROLE_KEY_PAGE_UP},
        {0x4C, TACT_ROLE_KEY_DELETE},
        {0x4D, TACT_ROLE_KEY_END},
        {0x4E, TACT_ROLE_KEY_PAGE_DOWN},
        {0x4F, TACT_ROLE_KEY_RIGHT},
        {0x50, TACT_ROLE_KEY_LEFT},
        {0x51, TACT_ROLE_KEY_DOWN},
        {0x52, TACT_ROLE_KEY_UP},
        {0x53, TACT_ROLE_KEY_NUM_LOCK},
        {0x54, TACT_ROLE_KEY_KP_DIVIDE},
        {0x55, TACT_ROLE_KEY_KP_MULTIPLY},
        {0x56, TACT_ROLE_KEY_KP_SUBTRACT},
        {0x57, TACT_ROLE_KEY_KP_ADD},
        {0x58, TACT_ROLE_KEY_KP_ENTER},
        {0x59, TACT_ROLE_KEY_KP_1},
        {0x62, TACT_ROLE_KEY_KP_0},
        {0x63, TACT_ROLE_KEY_KP_DECIMAL},
        {0x64, TACT_ROLE_KEY_BACKSLASH},
        {0x65, TACT_ROLE_KEY_MENU},
        {0xE0, TACT_ROLE_KEY_LEFT_CONTROL},
        {0xE1, TACT_ROLE_KEY_LEFT_SHIFT},
        {0xE2, TACT_ROLE_KEY_LEFT_ALT},
        {0xE3, TACT_ROLE_KEY_LEFT_SUPER},
        {0xE4, TACT_ROLE_KEY_RIGHT_CONTROL},
        {0xE5, TACT_ROLE_KEY_RIGHT_SHIFT},
        {0xE6, TACT_ROLE_KEY_RIGHT_ALT},
        {0xE7, TACT_ROLE_KEY_RIGHT_SUPER},
    };
    for (size_t i = 0; i < ARRAY_LEN(keys); ++i) {
        CHECK_EQ(tactus_hid_keyboard_usage_to_role(keys[i].usage),
                 keys[i].role);
        if (keys[i].role == TACT_ROLE_KEY_BACKSLASH) {
            CHECK_EQ(tactus_hid_keyboard_role_to_usage(keys[i].role), 0x31u);
        } else {
            CHECK_EQ(tactus_hid_keyboard_role_to_usage(keys[i].role),
                     keys[i].usage);
        }
    }
    CHECK_EQ(tactus_hid_keyboard_usage_to_role(0x00), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_keyboard_usage_to_role(0x32), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_keyboard_usage_to_role(0x66), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_keyboard_usage_to_role(0xE8), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_keyboard_role_to_usage(TACT_ROLE_NONE), 0u);
    CHECK_EQ(tactus_hid_keyboard_role_to_usage(TACT_ROLE_POINTER_X), 0u);

    const struct usage_role consumer[] = {
        {0xCD, TACT_ROLE_MEDIA_PLAY_PAUSE},
        {0xB7, TACT_ROLE_MEDIA_STOP},
        {0xB5, TACT_ROLE_MEDIA_NEXT},
        {0xB6, TACT_ROLE_MEDIA_PREVIOUS},
        {0xE9, TACT_ROLE_MEDIA_VOLUME_UP},
        {0xEA, TACT_ROLE_MEDIA_VOLUME_DOWN},
        {0xE2, TACT_ROLE_MEDIA_MUTE},
    };
    for (size_t i = 0; i < ARRAY_LEN(consumer); ++i) {
        CHECK_EQ(tactus_hid_consumer_usage_to_role(consumer[i].usage),
                 consumer[i].role);
    }
    CHECK_EQ(tactus_hid_consumer_usage_to_role(0x00), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_consumer_usage_to_role(0x0238), TACT_ROLE_NONE);

    const struct usage_role gamepad[] = {
        {1, TACT_ROLE_GAMEPAD_SOUTH},
        {2, TACT_ROLE_GAMEPAD_EAST},
        {3, TACT_ROLE_GAMEPAD_WEST},
        {4, TACT_ROLE_GAMEPAD_NORTH},
        {5, TACT_ROLE_GAMEPAD_LEFT_SHOULDER},
        {6, TACT_ROLE_GAMEPAD_RIGHT_SHOULDER},
        {7, TACT_ROLE_GAMEPAD_SELECT},
        {8, TACT_ROLE_GAMEPAD_START},
        {9, TACT_ROLE_GAMEPAD_HOME},
        {10, TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON},
        {11, TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON},
    };
    for (size_t i = 0; i < ARRAY_LEN(gamepad); ++i) {
        CHECK_EQ(tactus_hid_gamepad_button_to_role(gamepad[i].usage),
                 gamepad[i].role);
    }
    CHECK_EQ(tactus_hid_gamepad_button_to_role(0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_gamepad_button_to_role(12), TACT_ROLE_NONE);

    const struct usage_role pointer[] = {
        {1, TACT_ROLE_POINTER_BUTTON_LEFT},
        {2, TACT_ROLE_POINTER_BUTTON_RIGHT},
        {3, TACT_ROLE_POINTER_BUTTON_MIDDLE},
        {4, TACT_ROLE_POINTER_BUTTON_BACK},
        {5, TACT_ROLE_POINTER_BUTTON_FORWARD},
    };
    for (size_t i = 0; i < ARRAY_LEN(pointer); ++i) {
        CHECK_EQ(tactus_hid_pointer_button_to_role(pointer[i].usage),
                 pointer[i].role);
    }
    CHECK_EQ(tactus_hid_pointer_button_to_role(0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_pointer_button_to_role(6), TACT_ROLE_NONE);

    /* Shared control-role dispatch covers class-sensitive button/axis pages. */
    CHECK_EQ(tactus_hid_control_role(0, 0x07u, 0x04u, 0),
             TACT_ROLE_KEY_A);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_POINTER,
        0x09u, 1u, 0), TACT_ROLE_POINTER_BUTTON_LEFT);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_GAMEPAD,
        0x09u, 1u, 0), TACT_ROLE_GAMEPAD_SOUTH);
    CHECK_EQ(tactus_hid_control_role(0, 0x09u, 1u, 0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_POINTER,
        0x0Cu, 0x0238u, 1), TACT_ROLE_WHEEL_X);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_POINTER,
        0x0Cu, 0x0238u, 0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_control_role(0, 0x0Cu, 0xCDu, 0),
             TACT_ROLE_MEDIA_PLAY_PAUSE);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_POINTER,
        0x01u, 0x30u, 0), TACT_ROLE_POINTER_X);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_POINTER,
        0x01u, 0x31u, 0), TACT_ROLE_POINTER_Y);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_POINTER,
        0x01u, 0x38u, 0), TACT_ROLE_WHEEL_Y);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_GAMEPAD,
        0x01u, 0x30u, 1), TACT_ROLE_GAMEPAD_LEFT_STICK_X);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_GAMEPAD,
        0x01u, 0x30u, 0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_GAMEPAD,
        0x01u, 0x31u, 1), TACT_ROLE_GAMEPAD_LEFT_STICK_Y);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_GAMEPAD,
        0x01u, 0x33u, 1), TACT_ROLE_GAMEPAD_RIGHT_STICK_X);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_GAMEPAD,
        0x01u, 0x34u, 1), TACT_ROLE_GAMEPAD_RIGHT_STICK_Y);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_GAMEPAD,
        0x01u, 0x32u, 1), TACT_ROLE_GAMEPAD_LEFT_TRIGGER);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_GAMEPAD,
        0x01u, 0x35u, 1), TACT_ROLE_GAMEPAD_RIGHT_TRIGGER);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_JOYSTICK,
        0x01u, 0x36u, 1), TACT_ROLE_JOYSTICK_SLIDER);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_MULTI_AXIS,
        0x01u, 0x37u, 1), TACT_ROLE_JOYSTICK_DIAL);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_JOYSTICK,
        0x01u, 0x38u, 1), TACT_ROLE_JOYSTICK_WHEEL);
    CHECK_EQ(tactus_hid_control_role(0, 0x01u, 0x30u, 1),
             TACT_ROLE_NONE);
    CHECK_EQ(tactus_hid_control_role(TACT_DEVICE_CLASS_POINTER,
        0x0Du, 0x30u, 0), TACT_ROLE_NONE);

    CHECK_EQ(tactus_hid_device_class(0x01u, 0x01u),
             TACT_DEVICE_CLASS_POINTER);
    CHECK_EQ(tactus_hid_device_class(0x01u, 0x02u),
             TACT_DEVICE_CLASS_POINTER);
    CHECK_EQ(tactus_hid_device_class(0x01u, 0x04u),
             TACT_DEVICE_CLASS_JOYSTICK);
    CHECK_EQ(tactus_hid_device_class(0x01u, 0x05u),
             TACT_DEVICE_CLASS_GAMEPAD);
    CHECK_EQ(tactus_hid_device_class(0x01u, 0x06u),
             TACT_DEVICE_CLASS_KEYBOARD);
    CHECK_EQ(tactus_hid_device_class(0x01u, 0x07u),
             TACT_DEVICE_CLASS_KEYBOARD);
    CHECK_EQ(tactus_hid_device_class(0x01u, 0x08u),
             TACT_DEVICE_CLASS_MULTI_AXIS);
    CHECK_EQ(tactus_hid_device_class(0x01u, 0x80u),
             TACT_DEVICE_CLASS_OTHER);
    CHECK_EQ(tactus_hid_device_class(0x01u, 0x99u), 0u);
    CHECK_EQ(tactus_hid_device_class(0x0Cu, 0x01u),
             TACT_DEVICE_CLASS_MEDIA);
    CHECK_EQ(tactus_hid_device_class(0x0Cu, 0x02u), 0u);
    const uint32_t digitizers[] = {
        0x01u, 0x02u, 0x04u, 0x05u, 0x20u, 0x21u, 0x22u,
    };
    for (size_t i = 0; i < ARRAY_LEN(digitizers); ++i) {
        CHECK_EQ(tactus_hid_device_class(0x0Du, digitizers[i]),
                 TACT_DEVICE_CLASS_TABLET);
    }
    CHECK_EQ(tactus_hid_device_class(0x0Du, 0x42u), 0u);
    CHECK_EQ(tactus_hid_device_class(0x07u, 0x04u), 0u);
    return 0;
}

int test_clock(void) {
    tactus_test_clock_set(123456789ull);
    CHECK_U64(tact_now_ns(), 123456789ull);
    tactus_test_clock_set(42ull);
    CHECK_U64(tact_now_ns(), 42ull);
    tactus_test_clock_clear();
    const uint64_t a = tact_now_ns();
    CHECK(a > 0);
    const uint64_t b = tact_now_ns();
    CHECK(b >= a);

    uint64_t ns = 0;
    CHECK(tactus_timestamp_from_usec(1234, &ns));
    CHECK_U64(ns, 1234000);
    CHECK(!tactus_timestamp_from_usec(UINT64_MAX / 1000 + 1, &ns));
    CHECK(tactus_timestamp_from_timespec(2, 345, &ns));
    CHECK_U64(ns, 2000345000);
    CHECK(!tactus_timestamp_from_timespec(-1, 0, &ns));
    CHECK(!tactus_timestamp_from_timespec(0, 1000000, &ns));
    CHECK(!tactus_timestamp_from_timespec(
        (int64_t)(UINT64_MAX / 1000000000ull) + 1, 0, &ns));
    CHECK(tactus_timestamp_from_ticks(5, 1, 3, &ns));
    CHECK_U64(ns, 1);
    CHECK(tactus_timestamp_from_ticks(1, 100, 3, &ns));
    CHECK_U64(ns, 33);
    CHECK(tactus_timestamp_from_ticks(1000000000, 1, 1, &ns));
    CHECK_U64(ns, 1000000000);
    CHECK(tactus_timestamp_from_ticks(UINT64_MAX, 1, 1, &ns));
    CHECK_U64(ns, UINT64_MAX);
    /* Valid quotient even though numer/denom > 1 and rem*numer overflows. */
    CHECK(tactus_timestamp_from_ticks(2, UINT64_MAX, UINT64_MAX - 1, &ns));
    CHECK_U64(ns, 2);
    CHECK(!tactus_timestamp_from_ticks(UINT64_MAX, 2, 1, &ns));
    CHECK(!tactus_timestamp_from_ticks(1, 1, 0, &ns));
#ifdef TACTUS_HAS_EVDEV
    CHECK(tactus_evdev_timestamp_from_input_event(1, 2, &ns));
    CHECK_U64(ns, 1000002000);
#endif
    return 0;
}

int test_backend_selection(void) {
    CHECK(tact_capabilities_get(NULL) == NULL);
    CHECK_EQ(tact_set_capture(NULL, 1, 1), -1);
    CHECK(tact_load_devices(NULL) == NULL);
    tact_unload_devices(NULL);
    CHECK(tact_find_device(NULL, 1) == NULL);
    CHECK_EQ(tact_drain(NULL, NULL, 0), 0);
    tact_event polled = {0};
    CHECK_EQ(tact_poll_event(NULL, &polled), -1);
    CHECK_EQ(tact_poll_event(NULL, NULL), -1);
    tact_close(NULL);

    tact_config config = tact_config_default();
    config.backend = TACT_BACKEND_NONE;
    tact *none = tact_open(&config);
    CHECK(none != NULL);
    CHECK(((uintptr_t)none & 63u) == 0);
    const tact_capabilities *caps = tact_capabilities_get(none);
    CHECK(caps != NULL);
    CHECK_EQ(caps->backend, TACT_BACKEND_NONE);
    CHECK_EQ(caps->flags, 0);
    CHECK(caps->backend_name != NULL);
    CHECK(caps->unavailable_reason != NULL);
    CHECK(caps->unavailable_reason[0] != '\0');
    CHECK_EQ(tact_set_capture(none, 1, 1), 0);
    tact_device_list *empty = tact_load_devices(none);
    CHECK(empty != NULL);
    CHECK_EQ(empty->count, 0);
    CHECK(empty->items == NULL);
    tact_unload_devices(empty);
    tact_close(none);

    config.backend = (tact_backend)999;
    CHECK(tact_open(&config) == NULL);
    config.backend = (tact_backend)-1;
    CHECK(tact_open(&config) == NULL);

    tact *test = new_test();
    CHECK(test != NULL);
    caps = tact_capabilities_get(test);
    CHECK(caps != NULL);
    CHECK_EQ(caps->backend, TACT_BACKEND_TEST);
    CHECK_EQ(caps->flags, TACT_FEATURE_HOTPLUG | TACT_FEATURE_STATE_QUERY |
        TACT_FEATURE_CONTACTS | TACT_FEATURE_GESTURES | TACT_FEATURE_TEXT |
        TACT_FEATURE_OUTPUT | TACT_FEATURE_FRAME_GROUPING |
        TACT_FEATURE_GAMEPAD | TACT_FEATURE_ACTIVE_LAYOUT_TEXT |
        TACT_FEATURE_OUTPUT_LED | TACT_FEATURE_OUTPUT_RUMBLE |
        TACT_FEATURE_OUTPUT_REPORT);
    CHECK(caps->backend_name != NULL);
    CHECK(strcmp(caps->backend_name, "test") == 0);
    CHECK(caps->unavailable_reason == NULL);
    tact_close(test);

    tact *auto_input = tact_open(NULL);
    CHECK(auto_input != NULL);
    caps = tact_capabilities_get(auto_input);
    CHECK(caps != NULL);
    CHECK(caps->backend != TACT_BACKEND_AUTO);
    if (caps->backend == TACT_BACKEND_NONE) {
        CHECK(caps->flags == 0);
        CHECK(caps->unavailable_reason != NULL);
        CHECK(caps->unavailable_reason[0] != '\0');
    } else {
        CHECK(caps->backend_name != NULL);
        CHECK(strcmp(caps->backend_name, "none") != 0);
        CHECK(caps->unavailable_reason == NULL);
    }
    CHECK(caps->requested == TACT_BACKEND_AUTO);
    tact_close(auto_input);
    return 0;
}

int test_timestamp_metadata(void) {
    tact *t = new_test();
    CHECK(t != NULL);
    tactus_test_clock_set(1000);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);

    tactus_control_desc control = {
        .kind = TACT_CONTROL_KIND_BUTTON,
        .role = TACT_ROLE_GAMEPAD_SOUTH,
        .min_value = 0,
        .max_value = 1,
        .neutral_value = 0,
        .initial_value = 0,
        .initial_valid = 1,
        .name = "button",
    };
    const tactus_device_desc desc = {
        .name = "Timestamp Device",
        .vendor_id = 1,
        .product_id = 2,
        .bus = 3,
        .controls = &control,
        .control_count = 1,
        .max_contacts = 1,
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);

    tact_event events[8];
    tact_event_time times[8];
    CHECK_EQ(tact_drain_timed(
                 t, events, times, ARRAY_LEN(events)), 1);
    CHECK_EQ(events[0].type, TACT_EVENT_DEVICE_ADDED);
    CHECK_U64(times[0].event_ns, 1000);
    CHECK_U64(times[0].receipt_ns, 1000);
    CHECK_EQ(times[0].source, TACT_TIMESTAMP_RECEIPT);
    CHECK_U64(times[0].sequence, 1);

    const tactus_frame_entry entry_down = { .control_id = 1, .value = 1 };
    const tactus_frame_entry entry_up = { .control_id = 1, .value = 0 };
    tact_event_time time = {
        .event_ns = 5000,
        .receipt_ns = 4500,
        .source = TACT_TIMESTAMP_KERNEL,
        .resolution_ns = 1000,
    };
    CHECK_EQ(tact_test_submit_frame_timed(
                 t, id, &time, 0, &entry_down, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    /* A backwards native timestamp is clamped per device, preserving order. */
    tact_event_time backwards = {
        .event_ns = 4000,
        .receipt_ns = 4600,
        .source = TACT_TIMESTAMP_KERNEL,
        .resolution_ns = 1000,
    };
    CHECK_EQ(tact_test_submit_frame_timed(
                 t, id, &backwards, 0, &entry_up, 1), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);

    const size_t drained = tact_drain_timed(
        t, events, times, ARRAY_LEN(events));
    CHECK_EQ(drained, 2);
    CHECK_U64(events[0].timestamp_ns, 5000);
    CHECK_U64(events[1].timestamp_ns, 5000);
    CHECK_U64(times[0].event_ns, 5000);
    CHECK_U64(times[0].receipt_ns, 4500);
    CHECK_EQ(times[0].source, TACT_TIMESTAMP_KERNEL);
    CHECK_EQ(times[0].resolution_ns, 1000);
    CHECK_U64(times[1].receipt_ns, 4600);
    CHECK_EQ(times[1].source, TACT_TIMESTAMP_KERNEL);
    CHECK_U64(times[1].sequence, times[0].sequence + 1);
    CHECK(events[0].frame != events[1].frame);

    /* Equal timestamps preserve enqueue/control order and get unique sequence. */
    tactus_control_desc controls[2] = {
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_KEY_A,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "A",
        },
        {
            .kind = TACT_CONTROL_KIND_BUTTON,
            .role = TACT_ROLE_KEY_B,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .name = "B",
        },
    };
    const tactus_device_desc tie_desc = {
        .name = "Tie Device",
        .vendor_id = 4,
        .product_id = 5,
        .bus = 3,
        .controls = controls,
        .control_count = 2,
    };
    uint32_t tie_id = 0;
    CHECK_EQ(tact_test_add_device(t, &tie_desc, &tie_id), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain_timed(t, events, times, ARRAY_LEN(events)), 1);
    CHECK_EQ(events[0].type, TACT_EVENT_DEVICE_ADDED);
    const tactus_frame_entry tied_entries[2] = {
        { .control_id = 1, .value = 1 },
        { .control_id = 2, .value = 1 },
    };
    const tact_event_time tied_time = {
        .event_ns = 9000,
        .receipt_ns = 5000,
        .source = TACT_TIMESTAMP_KERNEL,
        .resolution_ns = 1000,
    };
    CHECK_EQ(tact_test_submit_frame_timed(
                 t, tie_id, &tied_time, 0, tied_entries, 2), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain_timed(t, events, times, ARRAY_LEN(events)), 2);
    CHECK_EQ(events[0].type, TACT_EVENT_CONTROL);
    CHECK_EQ(events[1].type, TACT_EVENT_CONTROL);
    CHECK_U64(events[0].timestamp_ns, 9000);
    CHECK_U64(events[1].timestamp_ns, 9000);
    CHECK_EQ(events[0].frame, events[1].frame);
    CHECK(events[0].control_id < events[1].control_id);
    CHECK_U64(times[1].sequence, times[0].sequence + 1);
    CHECK_EQ(times[0].source, TACT_TIMESTAMP_KERNEL);
    CHECK_EQ(times[1].source, TACT_TIMESTAMP_KERNEL);

    tact_event_time text_time = {
        .event_ns = 7000,
        .receipt_ns = 4800,
        .source = TACT_TIMESTAMP_OS_SERVER,
        .resolution_ns = 7,
    };
    CHECK_EQ(tact_test_submit_text_timed(t, id, &text_time, 'A'), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    CHECK_EQ(tact_drain_timed(t, events, times, ARRAY_LEN(events)), 1);
    CHECK_EQ(events[0].type, TACT_EVENT_TEXT);
    CHECK_U64(events[0].timestamp_ns, 7000);
    CHECK_U64(times[0].receipt_ns, 4800);
    CHECK_EQ(times[0].source, TACT_TIMESTAMP_OS_SERVER);
    CHECK_EQ(times[0].resolution_ns, 7);
    CHECK_U64(times[0].sequence, 7);

    tact_statistics stats;
    CHECK_EQ(tact_statistics_get(NULL, &stats), -1);
    CHECK_EQ(tact_statistics_get(t, NULL), -1);
    CHECK_EQ(tact_statistics_get(t, &stats), 0);
    CHECK_U64(stats.dropped, 0);
    CHECK_U64(stats.ordinary_dropped, 0);
    CHECK_U64(stats.critical_dropped, 0);
    CHECK_U64(stats.enqueue_attempts, 7);
    CHECK_U64(stats.enqueued, 7);
    CHECK_U64(stats.ring_high_water, 2);
    CHECK_U64(stats.ring_occupancy, 0);
    CHECK_U64(stats.last_event_ns, 7000);
    CHECK_U64(stats.last_receipt_ns, 4800);
    CHECK_U64(stats.last_sequence, 7);
    CHECK_EQ(stats.last_source, TACT_TIMESTAMP_OS_SERVER);
    CHECK_EQ(stats.last_resolution_ns, 7);
    CHECK_U64(stats.source_counts[TACT_TIMESTAMP_RECEIPT], 2);
    CHECK_U64(stats.source_counts[TACT_TIMESTAMP_OS_SERVER], 1);
    CHECK_U64(stats.source_counts[TACT_TIMESTAMP_KERNEL], 4);
    CHECK_U64(stats.source_counts[TACT_TIMESTAMP_HARDWARE], 0);
    CHECK_EQ(stats.ring_capacity, TACTUS_RING_CAPACITY);
    CHECK_EQ(stats.ring_ordinary_limit, TACTUS_RING_ORDINARY_LIMIT);
    CHECK_EQ(tact_drain_timed(t, NULL, times, 1), 0);
    CHECK_EQ(tact_drain_timed(t, events, NULL, 1), 0);

    const tact_capabilities *caps = tact_capabilities_get(t);
    CHECK(caps != NULL);
    CHECK_EQ(caps->requested, TACT_BACKEND_TEST);
    CHECK_EQ(caps->backend, TACT_BACKEND_TEST);
    CHECK(caps->backend_name != NULL);
    CHECK(strcmp(caps->backend_name, "test") == 0);
    CHECK(caps->unavailable_reason == NULL);
    CHECK(caps->diagnostics != NULL);
    CHECK(strstr(caps->diagnostics, "selected test") != NULL);
    CHECK_EQ(caps->fallback_attempts, 0);
    CHECK(caps->timestamp_source == TACT_TIMESTAMP_RECEIPT);
    CHECK_EQ(caps->timestamp_resolution_ns, 0);

    tactus_test_clock_clear();
    tact_close(t);
    return 0;
}

int test_ring_telemetry(void) {
    tactus_ring ring;
    tactus_ring_init(&ring, 0);
    tact_event ev = {0};
    ev.type = TACT_EVENT_CONTROL;
    ev.value = 1;
    tact_event_time time = {
        .event_ns = 100,
        .receipt_ns = 90,
        .source = TACT_TIMESTAMP_KERNEL,
        .resolution_ns = 5,
    };
    for (uint32_t i = 0; i < TACTUS_RING_ORDINARY_LIMIT; ++i) {
        ev.value = (int32_t)i;
        time.event_ns = 100 + i;
        time.receipt_ns = 90 + i;
        CHECK_EQ(tactus_ring_push_timed(&ring, &ev, &time, 0), 1);
    }
    for (uint32_t i = 0; i < 5; ++i) {
        CHECK_EQ(tactus_ring_push_timed(&ring, &ev, &time, 0), 0);
    }
    for (uint32_t i = 0; i < TACTUS_RING_RESERVE; ++i) {
        ev.value = (int32_t)(2000 + i);
        CHECK_EQ(tactus_ring_push_timed(&ring, &ev, &time, 1), 1);
    }
    for (uint32_t i = 0; i < 2; ++i) {
        CHECK_EQ(tactus_ring_push_timed(&ring, &ev, &time, 1), 0);
    }

    tact_statistics stats;
    tactus_ring_get_stats(&ring, &stats);
    CHECK_U64(stats.dropped, 7);
    CHECK_U64(stats.ordinary_dropped, 5);
    CHECK_U64(stats.critical_dropped, 2);
    CHECK_U64(stats.enqueue_attempts,
             TACTUS_RING_CAPACITY + 7);
    CHECK_U64(stats.enqueued, TACTUS_RING_CAPACITY);
    CHECK_U64(stats.ring_high_water, TACTUS_RING_CAPACITY);
    CHECK_U64(stats.ring_occupancy, TACTUS_RING_CAPACITY);
    CHECK_EQ(stats.last_source, TACT_TIMESTAMP_KERNEL);
    CHECK_EQ(stats.last_resolution_ns, 5);
    CHECK_U64(stats.source_counts[TACT_TIMESTAMP_KERNEL],
             TACTUS_RING_CAPACITY);

    tact_event out[4];
    tact_event_time out_time[4];
    CHECK_EQ(tactus_ring_drain_timed(&ring, out, out_time, 4), 4);
    CHECK_EQ(out[0].value, 0);
    CHECK_U64(out_time[0].sequence, 1);
    CHECK_U64(out_time[0].event_ns, 100);
    CHECK_U64(out_time[0].receipt_ns, 90);
    CHECK_EQ(out_time[0].source, TACT_TIMESTAMP_KERNEL);
    CHECK_EQ(out_time[0].resolution_ns, 5);
    CHECK_U64(out_time[3].sequence, 4);
    tactus_ring_get_stats(&ring, &stats);
    CHECK_U64(stats.ring_occupancy, TACTUS_RING_CAPACITY - 4);
    tactus_ring_destroy(&ring);
    return 0;
}

int test_synthetic_8khz_stress(void) {
    tact *t = new_captured_test();
    CHECK(t != NULL);

    tactus_control_desc control = {
        .kind = TACT_CONTROL_KIND_RELATIVE_AXIS,
        .role = TACT_ROLE_POINTER_X,
        .min_value = INT32_MIN,
        .max_value = INT32_MAX,
        .neutral_value = 0,
        .name = "pointer x",
    };
    const tactus_device_desc desc = {
        .name = "8kHz Synthetic Pointer",
        .vendor_id = 0x1234,
        .product_id = 0x8000,
        .bus = 3,
        .controls = &control,
        .control_count = 1,
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(t, &desc, &id), 0);
    CHECK_EQ(tact_test_barrier(t, -1), 0);
    tact_event added;
    CHECK_EQ(tact_drain(t, &added, 1), 1);
    CHECK_EQ(added.type, TACT_EVENT_DEVICE_ADDED);

    enum { FRAMES = 8000, BATCH = 64 };
    const uint64_t base_ns = 1000000;
    const uint64_t interval_ns = 125000; /* 8 kHz */
    uint64_t sequences[FRAMES];
    uint64_t timestamps[FRAMES];
    size_t total = 0;
    int32_t value = 1;

    for (size_t batch_start = 0; batch_start < FRAMES; batch_start += BATCH) {
        const size_t batch_count =
            FRAMES - batch_start < BATCH ? FRAMES - batch_start : BATCH;
        for (size_t i = 0; i < batch_count; ++i) {
            const size_t frame = batch_start + i;
            const uint64_t event_ns = base_ns + frame * interval_ns;
            tact_event_time time = {
                .event_ns = event_ns,
                .receipt_ns = event_ns + 500,
                .source = TACT_TIMESTAMP_KERNEL,
                .resolution_ns = 1000,
            };
            const tactus_frame_entry entry = {
                .control_id = 1,
                .value = value++,
            };
            CHECK_EQ(tact_test_submit_frame_timed(
                         t, id, &time, 0, &entry, 1), 0);
        }
        CHECK_EQ(tact_test_barrier(t, -1), 0);
        for (;;) {
            tact_event events[BATCH];
            tact_event_time times[BATCH];
            const size_t n = tact_drain_timed(
                t, events, times, ARRAY_LEN(events));
            if (n == 0) break;
            for (size_t i = 0; i < n; ++i) {
                CHECK(total < FRAMES);
                CHECK_EQ(events[i].type, TACT_EVENT_AXIS);
                CHECK_EQ(events[i].device_id, id);
                CHECK_U64(times[i].event_ns, events[i].timestamp_ns);
                CHECK_EQ(times[i].source, TACT_TIMESTAMP_KERNEL);
                CHECK_EQ(times[i].resolution_ns, 1000);
                sequences[total] = times[i].sequence;
                timestamps[total] = times[i].event_ns;
                ++total;
            }
        }
    }
    CHECK_EQ(total, FRAMES);
    for (size_t i = 0; i < FRAMES; ++i) {
        CHECK_U64(timestamps[i], base_ns + i * interval_ns);
        CHECK_U64(sequences[i], 2 + i);
    }

    tact_statistics stats;
    CHECK_EQ(tact_statistics_get(t, &stats), 0);
    CHECK_U64(stats.dropped, 0);
    CHECK_U64(stats.ordinary_dropped, 0);
    CHECK_U64(stats.critical_dropped, 0);
    CHECK_U64(stats.enqueue_attempts, FRAMES + 1);
    CHECK_U64(stats.enqueued, FRAMES + 1);
    CHECK(stats.ring_high_water >= 1);
    CHECK(stats.ring_high_water <= BATCH);
    CHECK_U64(stats.ring_occupancy, 0);
    CHECK_U64(stats.last_sequence, FRAMES + 1);
    CHECK_EQ(stats.last_source, TACT_TIMESTAMP_KERNEL);
    CHECK_U64(stats.last_event_ns,
             base_ns + (FRAMES - 1) * interval_ns);
    tactus_test_clock_clear();
    tact_close(t);
    return 0;
}

int test_backend_fallback(void) {
    tact_config config = tact_config_default();

    config.preferred = NULL;
    config.preferred_count = 1;
    CHECK(tact_open(&config) == NULL);
    tact_backend invalid_none[] = { TACT_BACKEND_NONE };
    config.preferred = invalid_none;
    CHECK(tact_open(&config) == NULL);
    tact_backend invalid_auto[] = { TACT_BACKEND_AUTO };
    config.preferred = invalid_auto;
    CHECK(tact_open(&config) == NULL);
    tact_backend invalid_enum[] = { (tact_backend)999 };
    config.preferred = invalid_enum;
    CHECK(tact_open(&config) == NULL);

    /* preferred_count == 0 means the selector field is authoritative. */
    config.preferred = invalid_none;
    config.preferred_count = 0;
    tact *auto_input = tact_open(&config);
    CHECK(auto_input != NULL);
    const tact_capabilities *auto_caps = tact_capabilities_get(auto_input);
    CHECK(auto_caps && auto_caps->requested == TACT_BACKEND_AUTO);
    tact_close(auto_input);

    tact_backend only_test[] = { TACT_BACKEND_TEST };
    config.preferred = only_test;
    config.preferred_count = 1;
    tact *pref = tact_open(&config);
    CHECK(pref != NULL);
    const tact_capabilities *caps = tact_capabilities_get(pref);
    CHECK(caps && caps->backend == TACT_BACKEND_TEST);
    CHECK(caps && caps->requested == TACT_BACKEND_AUTO);
    CHECK_EQ(caps->fallback_attempts, 0);
    tact_close(pref);

    tactus_test_fail_backend_start(TACT_BACKEND_TEST);
    char create_error[256];
    config = tact_config_default();
    config.backend = TACT_BACKEND_TEST;
    config.error = create_error;
    config.error_capacity = sizeof create_error;
    tact *failed = tact_open(&config);
    CHECK(failed == NULL);
    CHECK(strstr(create_error, "test") != NULL);
    CHECK(strstr(create_error, "test-injected") != NULL);
    config.error = NULL;
    config.error_capacity = 0;
    CHECK(tact_open(&config) == NULL);
    tactus_test_clear_backend_failures();

#ifdef TACTUS_HAS_EVDEV
    tactus_test_fail_backend_start(TACT_BACKEND_EVDEV);
    tact_backend chain[] = { TACT_BACKEND_EVDEV, TACT_BACKEND_TEST };
    config = tact_config_default();
    config.preferred = chain;
    config.preferred_count = ARRAY_LEN(chain);
    pref = tact_open(&config);
    CHECK(pref != NULL);
    caps = tact_capabilities_get(pref);
    CHECK(caps && caps->backend == TACT_BACKEND_TEST);
    CHECK_EQ(caps->requested, TACT_BACKEND_AUTO);
    CHECK_EQ(caps->fallback_attempts, 1);
    CHECK(strstr(caps->diagnostics, "evdev") != NULL);
    CHECK(strstr(caps->diagnostics, "selected test") != NULL);
    tact_close(pref);
    tactus_test_clear_backend_failures();
#endif
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Ring                                                                      */
/* ------------------------------------------------------------------------- */

int test_ring(void) {
    tactus_ring ring;
    tactus_ring_init(&ring, 0);

    tact_event ev = {0};
    for (uint32_t i = 0; i < TACTUS_RING_ORDINARY_LIMIT; ++i) {
        ev.value = (int32_t)i;
        CHECK_EQ(tactus_ring_push(&ring, &ev), 1);
    }
    CHECK_U64(tactus_ring_dropped(&ring), 0);

    for (uint32_t i = 0; i < 17; ++i) {
        ev.value = (int32_t)(9000 + i);
        CHECK_EQ(tactus_ring_push(&ring, &ev), 0);
    }
    CHECK_U64(tactus_ring_dropped(&ring), 17);

    for (uint32_t i = 0; i < TACTUS_RING_RESERVE; ++i) {
        ev.value = (int32_t)(100000 + i);
        CHECK_EQ(tactus_ring_push_critical(&ring, &ev), 1);
    }
    CHECK_U64(tactus_ring_dropped(&ring), 17);

    ev.value = -1;
    CHECK_EQ(tactus_ring_push_critical(&ring, &ev), 0);
    CHECK_EQ(tactus_ring_push(&ring, &ev), 0);
    CHECK_U64(tactus_ring_dropped(&ring), 19);

    tact_event out[2050];
    CHECK_EQ(tactus_ring_drain(&ring, out, 10), 10);
    CHECK_EQ(out[0].value, 0);
    CHECK_EQ(out[9].value, 9);

    const size_t rest =
        tactus_ring_drain(&ring, out, ARRAY_LEN(out));
    CHECK_EQ(rest, TACTUS_RING_CAPACITY - 10);
    CHECK_EQ(out[0].value, 10);
    CHECK_EQ(out[TACTUS_RING_ORDINARY_LIMIT - 11].value,
             (int32_t)(TACTUS_RING_ORDINARY_LIMIT - 1));
    CHECK_EQ(out[TACTUS_RING_ORDINARY_LIMIT - 10].value, 100000);
    CHECK_EQ(out[TACTUS_RING_ORDINARY_LIMIT - 10 +
                 TACTUS_RING_RESERVE - 1].value,
             100000 + (int32_t)TACTUS_RING_RESERVE - 1);
    CHECK_EQ(tactus_ring_drain(&ring, out, ARRAY_LEN(out)), 0);

    /* Wrapped slots after head/tail pass the ring capacity. */
    for (uint32_t i = 0; i < 5; ++i) {
        ev.value = (int32_t)(200 + i);
        CHECK_EQ(tactus_ring_push(&ring, &ev), 1);
    }
    CHECK_EQ(tactus_ring_drain(&ring, out, 3), 3);
    CHECK_EQ(out[0].value, 200);
    CHECK_EQ(out[2].value, 202);
    ev.value = 205;
    CHECK_EQ(tactus_ring_push_critical(&ring, &ev), 1);
    CHECK_EQ(tactus_ring_drain(&ring, out, ARRAY_LEN(out)), 3);
    CHECK_EQ(out[0].value, 203);
    CHECK_EQ(out[1].value, 204);
    CHECK_EQ(out[2].value, 205);
    tactus_ring_destroy(&ring);
    return 0;
}


typedef struct test_hook_ctx {
    _Atomic size_t allocations;
    _Atomic size_t frees;
    _Atomic uint64_t now_ns;
} test_hook_ctx;

static void *test_hook_alloc(void *user, size_t size) {
    test_hook_ctx *ctx = (test_hook_ctx *)user;
    void *memory = malloc(size);
    if (memory) {
        (void)atomic_fetch_add_explicit(
            &ctx->allocations, 1, memory_order_relaxed);
    }
    return memory;
}

static void test_hook_free(void *user, void *ptr) {
    if (!ptr) return;
    test_hook_ctx *ctx = (test_hook_ctx *)user;
    (void)atomic_fetch_add_explicit(&ctx->frees, 1, memory_order_relaxed);
    free(ptr);
}

static uint64_t test_hook_clock(void *user) {
    test_hook_ctx *ctx = (test_hook_ctx *)user;
    return atomic_load_explicit(&ctx->now_ns, memory_order_relaxed);
}

int test_hooks_and_caller_driven(void) {
    test_hook_ctx ctx;
    atomic_init(&ctx.allocations, 0);
    atomic_init(&ctx.frees, 0);
    atomic_init(&ctx.now_ns, 424242u);

    char error[128] = {0};
    tact_config config = tact_config_default();
    config.backend = TACT_BACKEND_TEST;
    config.error = error;
    config.error_capacity = sizeof error;

    tact_hooks invalid = {
        .user = &ctx,
        .alloc = test_hook_alloc,
        .free = NULL,
        .clock_ns = test_hook_clock,
    };
    config.hooks = &invalid;
    CHECK(tact_open(&config) == NULL);
    CHECK(error[0] != '\0');

    tact *threaded = new_test();
    CHECK(threaded != NULL);
    tact_event event = {0};
    CHECK_EQ(tact_wait_event(threaded, &event, 0), -1);
    tact_close(threaded);

    tact_hooks hooks = {
        .user = &ctx,
        .alloc = test_hook_alloc,
        .free = test_hook_free,
        .clock_ns = test_hook_clock,
    };
    config.hooks = &hooks;
    config.caller_driven = 1;
    config.ring_capacity = 256;
    error[0] = '\0';
    tact *input = tact_open(&config);
    CHECK(input != NULL);
    if (!input) return 0;
    const tact_capabilities *caps = tact_capabilities_get(input);
    CHECK(caps && caps->backend == TACT_BACKEND_TEST);
    CHECK(atomic_load_explicit(&ctx.allocations, memory_order_relaxed) > 0);

    const tact_output_desc led = {
        .kind = TACT_OUTPUT_KIND_LED,
        .min_value = 0,
        .max_value = 1,
        .name = "LED",
    };
    const tact_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 1,
        .product_id = 2,
        .name = "Caller-driven Pad",
        .outputs = &led,
        .output_count = 1,
    };
    uint32_t id = 0;
    CHECK_EQ(tact_test_add_device(input, &desc, &id), 0);
    CHECK(id != 0);

    CHECK_EQ(tact_wait_event(input, &event, 1000), 1);
    CHECK_EQ(event.type, TACT_EVENT_DEVICE_ADDED);
    CHECK_U64(event.timestamp_ns, 424242u);

    tact_device_list *snapshot = tact_load_devices(input);
    CHECK(snapshot && snapshot->count == 1);

    tact_test_pause(input);
    CHECK_EQ(tact_test_barrier(input, 0), -1);
    CHECK_EQ(tact_test_barrier(input, 20), -1);
    tact_test_resume(input);
    CHECK_EQ(tact_test_barrier(input, 0), 0);

    /* A caller-driven handle queues up to the fixed output capacity and drains
     * it when the owner calls tact_wait_event(). */
    for (int i = 0; i < (int)TACTUS_OUTPUT_QUEUE_CAPACITY; ++i) {
        CHECK_EQ(tact_set_output(input, id, 1, i & 1), 0);
    }
    CHECK_EQ(tact_set_output(input, id, 1, 1), -1);
    CHECK_EQ(tact_test_output_count(input), 0);
    CHECK_EQ(tact_wait_event(input, &event, 0), 0);
    CHECK_EQ(tact_test_output_count(input), TACTUS_OUTPUT_QUEUE_CAPACITY);
    CHECK_EQ(tact_set_output(input, id, 1, 1), 0);
    CHECK_EQ(tact_wait_event(input, &event, 0), 0);
    CHECK_EQ(tact_test_output_count(input), TACTUS_OUTPUT_QUEUE_CAPACITY + 1);
    CHECK_EQ(tact_wait_event(input, &event, 1), 0);

    tact_close(input);
    const size_t before_unload =
        atomic_load_explicit(&ctx.frees, memory_order_relaxed);
    CHECK(before_unload <
          atomic_load_explicit(&ctx.allocations, memory_order_relaxed));
    tact_unload_devices(snapshot);
    CHECK_EQ(atomic_load_explicit(&ctx.allocations, memory_order_relaxed),
             atomic_load_explicit(&ctx.frees, memory_order_relaxed));
    return 0;
}
