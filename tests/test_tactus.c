/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Tactus 1.0.0 core, fake backend, registry, ring, capture, and mapping tests.
 * The test executable compiles the internal contract and the platform backends
 * included by the build system.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "../src/tactus_internal.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#endif

#if defined(TACTUS_HAS_EVDEV) || defined(TACTUS_HAS_WAYLAND) || \
    defined(TACTUS_HAS_X11)
#include <linux/input-event-codes.h>
#endif

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                        \
        }                                                                    \
    } while (0)

#define CHECK_EQ(actual, expected)                                           \
    do {                                                                     \
        const long long _a = (long long)(actual);                            \
        const long long _e = (long long)(expected);                          \
        if (_a != _e) {                                                      \
            fprintf(stderr,                                                  \
                    "FAIL %s:%d: %s == %lld, expected %s == %lld\n",        \
                    __FILE__, __LINE__, #actual, _a, #expected, _e);         \
            return 1;                                                        \
        }                                                                    \
    } while (0)

#define CHECK_U64(actual, expected)                                          \
    do {                                                                     \
        const unsigned long long _a = (unsigned long long)(actual);          \
        const unsigned long long _e = (unsigned long long)(expected);        \
        if (_a != _e) {                                                      \
            fprintf(stderr,                                                  \
                    "FAIL %s:%d: %s == %llu, expected %s == %llu\n",        \
                    __FILE__, __LINE__, #actual, _a, #expected, _e);         \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static int expect_event(
    const tact_event *e,
    uint32_t type,
    uint32_t flags,
    uint32_t device_id,
    uint32_t control_id,
    tact_control_role role,
    int32_t value,
    uint32_t frame) {
    return e->type == type && e->flags == flags && e->device_id == device_id &&
           e->control_id == control_id && e->role == role &&
           e->value == value && e->frame == frame;
}

static tact *new_fake(void) {
    tact *t = tact_create(TACT_BACKEND_FAKE);
    return t;
}

/* ------------------------------------------------------------------------- */
/* Constants, helpers, clock, selection                                      */
/* ------------------------------------------------------------------------- */

static int test_constants_and_helpers(void) {
    CHECK_EQ(TACT_VERSION_MAJOR, 1);
    CHECK_EQ(TACT_VERSION_MINOR, 1);
    CHECK_EQ(TACT_VERSION_PATCH, 0);
    CHECK(strcmp(TACT_VERSION_STRING, "1.1.0") == 0);

    CHECK_EQ(TACT_BACKEND_NONE, 0);
    CHECK_EQ(TACT_BACKEND_AUTO, 1);
    CHECK_EQ(TACT_BACKEND_X11_XI2, 2);
    CHECK_EQ(TACT_BACKEND_EVDEV, 3);
    CHECK_EQ(TACT_BACKEND_WIN32, 4);
    CHECK_EQ(TACT_BACKEND_MACOS_HID, 5);
    CHECK_EQ(TACT_BACKEND_FAKE, 6);
    CHECK_EQ(TACT_BACKEND_WAYLAND, 7);
    CHECK_EQ(TACT_EVENT_DEVICE_ADDED, 1);
    CHECK_EQ(TACT_EVENT_DEVICE_REMOVED, 2);
    CHECK_EQ(TACT_EVENT_CONTROL, 3);
    CHECK_EQ(TACT_EVENT_AXIS, 4);
    CHECK_EQ(TACT_EVENT_CONTACT, 5);
    CHECK_EQ(TACT_EVENT_GESTURE, 6);
    CHECK_EQ(TACT_EVENT_TEXT, 7);
    CHECK_EQ(TACT_CAP_HOTPLUG, 1u << 0);
    CHECK_EQ(TACT_CAP_STATE_QUERY, 1u << 1);
    CHECK_EQ(TACT_CAP_CONTACTS, 1u << 2);
    CHECK_EQ(TACT_CAP_GESTURES, 1u << 3);
    CHECK_EQ(TACT_CAP_TEXT, 1u << 4);
    CHECK_EQ(TACT_CAP_OUTPUT, 1u << 5);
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
    CHECK_EQ(TACT_GAMEPAD_LAYOUT_GENERIC, 0);
    CHECK_EQ(TACT_GAMEPAD_LAYOUT_XBOX, 1);
    CHECK_EQ(TACT_GAMEPAD_LAYOUT_PLAYSTATION, 2);
    CHECK_EQ(TACT_GAMEPAD_LAYOUT_NINTENDO, 3);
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

static int test_normalize_axis(void) {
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

static int test_hid_helpers(void) {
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

static int test_hid_usage_mapping(void) {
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

static int test_clock(void) {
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

static int test_backend_selection(void) {
    CHECK(tact_capabilities_get(NULL) == NULL);
    CHECK_EQ(tact_set_capture(NULL, 1, 1), -1);
    CHECK(tact_load_devices(NULL) == NULL);
    tact_unload_devices(NULL);
    CHECK(tact_find_device(NULL, 1) == NULL);
    CHECK_EQ(tact_drain(NULL, NULL, 0), 0);
    CHECK_U64(tact_dropped_count(NULL), 0);
    tact_destroy(NULL);

    tact *none = tact_create(TACT_BACKEND_NONE);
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
    tact_destroy(none);

    CHECK(tact_create((tact_backend)999) == NULL);
    CHECK(tact_create((tact_backend)-1) == NULL);

    tact *fake = new_fake();
    CHECK(fake != NULL);
    caps = tact_capabilities_get(fake);
    CHECK(caps != NULL);
    CHECK_EQ(caps->backend, TACT_BACKEND_FAKE);
    CHECK_EQ(caps->flags, TACT_CAP_HOTPLUG | TACT_CAP_STATE_QUERY |
        TACT_CAP_CONTACTS | TACT_CAP_GESTURES | TACT_CAP_TEXT |
        TACT_CAP_OUTPUT);
    CHECK(caps->backend_name != NULL);
    CHECK(strcmp(caps->backend_name, "fake") == 0);
    CHECK(caps->unavailable_reason == NULL);
    tact_destroy(fake);

    tact *auto_input = tact_create(TACT_BACKEND_AUTO);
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
    tact_destroy(auto_input);
    return 0;
}

static int test_timestamp_metadata(void) {
    tact *t = new_fake();
    CHECK(t != NULL);
    tactus_test_clock_set(1000);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_submit_frame_timed(
                 t, id, &time, 0, &entry_down, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    /* A backwards native timestamp is clamped per device, preserving order. */
    tact_event_time backwards = {
        .event_ns = 4000,
        .receipt_ns = 4600,
        .source = TACT_TIMESTAMP_KERNEL,
        .resolution_ns = 1000,
    };
    CHECK_EQ(tactus_fake_submit_frame_timed(
                 t, id, &backwards, 0, &entry_up, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_add_device(t, &tie_desc, &tie_id), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_frame_timed(
                 t, tie_id, &tied_time, 0, tied_entries, 2), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_text_timed(t, id, &text_time, 'A'), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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

    tact_backend_info info;
    CHECK_EQ(tact_backend_info_get(NULL, &info), -1);
    CHECK_EQ(tact_backend_info_get(t, NULL), -1);
    CHECK_EQ(tact_backend_info_get(t, &info), 0);
    CHECK_EQ(info.requested, TACT_BACKEND_FAKE);
    CHECK_EQ(info.backend, TACT_BACKEND_FAKE);
    CHECK(info.backend_name != NULL);
    CHECK(strcmp(info.backend_name, "fake") == 0);
    CHECK(info.unavailable_reason == NULL);
    CHECK(info.diagnostics != NULL);
    CHECK(strstr(info.diagnostics, "selected fake") != NULL);
    CHECK_EQ(info.fallback_attempts, 0);

    tactus_test_clock_clear();
    tact_destroy(t);
    return 0;
}

static int test_ring_telemetry(void) {
    tactus_ring ring;
    tactus_ring_init(&ring);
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
    return 0;
}

static int test_synthetic_8khz_stress(void) {
    tact *t = new_fake();
    CHECK(t != NULL);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
            CHECK_EQ(tactus_fake_submit_frame_timed(
                         t, id, &time, 0, &entry, 1), 0);
        }
        CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    tact_destroy(t);
    return 0;
}

static int test_backend_fallback(void) {
    CHECK(tact_create_preferred(NULL, 1) == NULL);
    tact_backend invalid_none[] = { TACT_BACKEND_NONE };
    CHECK(tact_create_preferred(invalid_none, 1) == NULL);
    tact_backend invalid_auto[] = { TACT_BACKEND_AUTO };
    CHECK(tact_create_preferred(invalid_auto, 1) == NULL);
    tact_backend invalid_enum[] = { (tact_backend)999 };
    CHECK(tact_create_preferred(invalid_enum, 1) == NULL);
    CHECK(tact_create_preferred(invalid_none, 0) == NULL);

    tact *pref = tact_create_preferred(invalid_none + 0, 0);
    CHECK(pref == NULL);

    tact_backend only_fake[] = { TACT_BACKEND_FAKE };
    pref = tact_create_preferred(only_fake, 1);
    CHECK(pref != NULL);
    const tact_capabilities *caps = tact_capabilities_get(pref);
    CHECK(caps && caps->backend == TACT_BACKEND_FAKE);
    tact_backend_info info;
    CHECK_EQ(tact_backend_info_get(pref, &info), 0);
    CHECK_EQ(info.backend, TACT_BACKEND_FAKE);
    CHECK_EQ(info.fallback_attempts, 0);
    tact_destroy(pref);

    tactus_test_fail_backend_start(TACT_BACKEND_FAKE);
    tact *failed = tact_create(TACT_BACKEND_FAKE);
    CHECK(failed != NULL);
    caps = tact_capabilities_get(failed);
    CHECK(caps && caps->backend == TACT_BACKEND_NONE);
    CHECK(caps->unavailable_reason != NULL);
    CHECK_EQ(tact_backend_info_get(failed, &info), 0);
    CHECK_EQ(info.requested, TACT_BACKEND_FAKE);
    CHECK_EQ(info.backend, TACT_BACKEND_NONE);
    CHECK_EQ(info.fallback_attempts, 1);
    CHECK(strstr(info.diagnostics, "fake") != NULL);
    CHECK(strstr(info.diagnostics, "test-injected") != NULL);
    tact_destroy(failed);
    tactus_test_clear_backend_failures();

#ifdef TACTUS_HAS_EVDEV
    tactus_test_fail_backend_start(TACT_BACKEND_EVDEV);
    tact_backend chain[] = { TACT_BACKEND_EVDEV, TACT_BACKEND_FAKE };
    pref = tact_create_preferred(chain, ARRAY_LEN(chain));
    CHECK(pref != NULL);
    caps = tact_capabilities_get(pref);
    CHECK(caps && caps->backend == TACT_BACKEND_FAKE);
    CHECK_EQ(tact_backend_info_get(pref, &info), 0);
    CHECK_EQ(info.requested, TACT_BACKEND_AUTO);
    CHECK_EQ(info.backend, TACT_BACKEND_FAKE);
    CHECK_EQ(info.fallback_attempts, 1);
    CHECK(strstr(info.diagnostics, "evdev") != NULL);
    CHECK(strstr(info.diagnostics, "selected fake") != NULL);
    tact_destroy(pref);
    tactus_test_clear_backend_failures();
#endif
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Ring                                                                      */
/* ------------------------------------------------------------------------- */

static int test_ring(void) {
    tactus_ring ring;
    tactus_ring_init(&ring);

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
    CHECK_EQ(out[1525].value, 1535);
    CHECK_EQ(out[1526].value, 100000);
    CHECK_EQ(out[1526 + TACTUS_RING_RESERVE - 1].value,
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
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Registry, snapshots, topology events                                     */
/* ------------------------------------------------------------------------- */

static int test_device_snapshots(void) {
    tact *t = new_fake();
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
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_add_device(t, &empty_desc, &id2), 0);
    CHECK_EQ(id2, 2);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_remove_device(t, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_add_device(t, &empty_desc, &id3), 0);
    CHECK(id3 > id2);
    CHECK_EQ(id3, 3);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 3, 0,
                       TACT_ROLE_NONE, 0, 0));

    tact_device_list *owned = tact_load_devices(t);
    CHECK(owned && owned->count == 2);
    tact_destroy(t);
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

static int test_removal_rules(void) {
    init_removal_descriptor();

    /* Removing while inactive emits only topology; no synthetic values. */
    tact *inactive = new_fake();
    CHECK(inactive != NULL);
    uint32_t inactive_id = 0;
    CHECK_EQ(tactus_fake_add_device(inactive, &removal_device_desc, &inactive_id),
             0);
    CHECK_EQ(tactus_fake_barrier(inactive, 0), 0);
    tact_event events[16];
    CHECK_EQ(tact_drain(inactive, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, inactive_id, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK_EQ(tactus_fake_remove_device(inactive, inactive_id), 0);
    CHECK_EQ(tactus_fake_barrier(inactive, 0), 0);
    CHECK_EQ(tact_drain(inactive, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_REMOVED, 0,
                       inactive_id, 0, TACT_ROLE_NONE, 0, 0));
    CHECK_EQ(tactus_fake_remove_device(inactive, inactive_id), -1);
    CHECK_EQ(tactus_fake_remove_device(inactive, 0), -1);
    CHECK_EQ(tactus_fake_add_device(inactive, NULL, NULL), -1);
    tactus_device_desc bad_desc = {
        .name = "bad",
        .controls = NULL,
        .control_count = 1,
    };
    CHECK_EQ(tactus_fake_add_device(inactive, &bad_desc, NULL), -1);
    CHECK_EQ(tactus_fake_set_resync(inactive, inactive_id, NULL, 0), -1);
    CHECK_EQ(tactus_fake_set_resync(inactive, 0, NULL, 0), -1);
    CHECK_EQ(tactus_fake_submit_frame(inactive, 0, 0, 0, NULL, 0), -1);
    CHECK_EQ(tactus_fake_submit_frame(inactive, 1, 0, 0, NULL, 1), -1);
    CHECK_EQ(tactus_fake_barrier(NULL, 0), -1);
    tact_destroy(inactive);

    /* Removing while captured neutralizes eligible controls first. */
    tact *active = new_fake();
    CHECK(active != NULL);
    tactus_test_clock_set(2000);
    CHECK_EQ(tact_set_capture(active, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(active, 0), 0);

    uint32_t id = 0;
    CHECK_EQ(tactus_fake_add_device(active, &removal_device_desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tactus_fake_barrier(active, 0), 0);
    CHECK_EQ(tact_drain(active, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK_U64(events[0].timestamp_ns, 2000);

    tactus_test_clock_set(2500);
    CHECK_EQ(tactus_fake_remove_device(active, id), 0);
    CHECK_EQ(tactus_fake_barrier(active, 0), 0);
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
    tact_destroy(active);
    tactus_test_clock_clear();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Frame submission, normalization, per-device frame sequences              */
/* ------------------------------------------------------------------------- */

static int test_deferred_registration(void) {
    tact *t = tact_create(TACT_BACKEND_NONE);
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
    tact_destroy(t);
    return 0;
}

static int test_normalization_and_frames(void) {
    tact *t = new_fake();
    CHECK(t != NULL);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_frame(
                 t, id, 0, 0, first, ARRAY_LEN(first)),
             0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_frame(
                 t, id, 5555, 0, second, ARRAY_LEN(second)),
             0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 3);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 0, 2));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, 0, 1, 3,
                       TACT_ROLE_NONE, 0, 2));
    CHECK(expect_event(&events[2], TACT_EVENT_AXIS, 0, 1, 4,
                       TACT_ROLE_POINTER_X, INT32_MIN, 2));
    for (size_t i = 0; i < 3; ++i) CHECK_U64(events[i].timestamp_ns, 5555);

    tactus_frame_entry explicit_frame[] = {{2, 0, 0}};
    CHECK_EQ(tactus_fake_submit_frame(t, id, 6666, 77, explicit_frame, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 2,
                       TACT_ROLE_SWITCH_LID, 0, 77));
    CHECK_U64(events[0].timestamp_ns, 6666);

    tactus_frame_entry auto_after_explicit[] = {{1, 99, 0}};
    CHECK_EQ(tactus_fake_submit_frame(
                 t, id, 0, 0, auto_after_explicit, 1),
             0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_add_device(t, &desc2, &id2), 0);
    CHECK_EQ(id2, 2);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 2, 0,
                       TACT_ROLE_NONE, 0, 0));
    tactus_frame_entry second_dev[] = {{1, 1, 0}};
    CHECK_EQ(tactus_fake_submit_frame(t, id2, 0, 0, second_dev, 1), 0);
    CHECK_EQ(tactus_fake_submit_frame(t, id, 0, 0, second_dev, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 2);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 2, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 1));
    CHECK(expect_event(&events[1], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 79));
    CHECK_U64(events[0].timestamp_ns, 4321);
    CHECK_U64(events[1].timestamp_ns, 4321);

    /* Unknown devices and zero-length frames are harmless; bad args fail. */
    CHECK_EQ(tactus_fake_submit_frame(t, 999, 0, 0, second_dev, 1), 0);
    CHECK_EQ(tactus_fake_submit_frame(t, id, 0, 0, NULL, 0), 0);
    CHECK_EQ(tactus_fake_submit_frame(t, 1, 0, 0, NULL, 1), -1);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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

    tact_destroy(t);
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

static int test_capture_and_resync(void) {
    tact *t = new_fake();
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
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_set_resync(
                 t, id, resync_entries, ARRAY_LEN(resync_entries)),
             0);

    /* Inactive frame is dropped; queued stale frame is flushed on entry. */
    tactus_frame_entry stale[] = {{1, 0, 0}};
    tactus_test_clock_set(7000);
    CHECK_EQ(tactus_fake_submit_frame(t, id, 111111, 50, stale, 1), 0);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_frame(t, id, 0, 0, live, ARRAY_LEN(live)),
             0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    /* Inactive input is dropped without changing state or emitting events. */
    tactus_frame_entry inactive[] = {
        {1, 1, 0},
        {2, 0, 0},
        {3, 4, 0},
        {4, 100, 0},
        {8, 500, 0},
    };
    CHECK_EQ(tactus_fake_submit_frame(
                 t, id, 1234, 0, inactive, ARRAY_LEN(inactive)),
             0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);
    CHECK(snapshot_control_is(t, 1, 1, 0, 1));
    CHECK(snapshot_control_is(t, 1, 2, 1, 1));
    CHECK(snapshot_control_is(t, 1, 3, 0, 1));
    CHECK(snapshot_control_is(t, 1, 4, 0, 1));
    CHECK(snapshot_control_is(t, 1, 8, -100, 1));

    /* Re-entry flushes and resyncs again with a new frame sequence. */
    tactus_test_clock_set(9000);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_frame(t, id, 0, 0, live2, ARRAY_LEN(live2)),
             0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_set_resync(t, id, NULL, 0), 0);
    CHECK_EQ(tactus_fake_set_resync(t, 999, NULL, 0), -1);
    tactus_test_clock_set(11000);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_frame(
                 t, id, 12000, 0, forced_resync, ARRAY_LEN(forced_resync)),
             0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 2);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, resync_flags, 1, 1,
                       TACT_ROLE_GAMEPAD_SOUTH, 1, 5));
    CHECK(expect_event(&events[1], TACT_EVENT_AXIS, resync_flags, 1, 6,
                       TACT_ROLE_POINTER_X, 3, 5));
    CHECK_U64(events[0].timestamp_ns, 12000);
    CHECK_U64(events[1].timestamp_ns, 12000);

    tact_destroy(t);
    tactus_test_clock_clear();
    return 0;
}

static int test_capture_rapid_reentry(void) {
    tact *t = new_fake();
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
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);

    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    const tactus_frame_entry live[] = {{1, 1, 0}, {2, 500, 0}};
    CHECK_EQ(tactus_fake_submit_frame(t, id, 0, 0, live, 2), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 2);
    CHECK(snapshot_control_is(t, id, 1, 1, 1));
    CHECK(snapshot_control_is(t, id, 2, 500, 1));

    /* Publish leave and re-enter before the input thread observes either.
     * Release neutralization must still run, even though capture is active
     * again, before the entry path proceeds. */
    tactus_test_clock_set(13000);
    tactus_fake_pause(t);
    CHECK_EQ(tact_set_capture(t, 0, 1), 0);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    tactus_fake_resume(t);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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

    tact_destroy(t);
    tactus_test_clock_clear();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* End-to-end critical reserve under ordinary flood                         */
/* ------------------------------------------------------------------------- */

static int test_reserve_end_to_end(void) {
    tact *t = new_fake();
    CHECK(t != NULL);
    tact_event events[2048];
    tactus_test_clock_set(50000);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(expect_event(&events[0], TACT_EVENT_DEVICE_ADDED, 0, 1, 0,
                       TACT_ROLE_NONE, 0, 0));

    tactus_frame_entry hold = {1, 1, 0};
    CHECK_EQ(tactus_fake_submit_frame(t, id, 0, 0, &hold, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_U64(tact_dropped_count(t), 0);

    const size_t flood_count = 2000;
    tactus_frame_entry *flood =
        (tactus_frame_entry *)calloc(flood_count, sizeof(*flood));
    CHECK(flood != NULL);
    for (size_t i = 0; i < flood_count; ++i) {
        flood[i].control_id = 2;
        flood[i].value = (int32_t)i;
    }
    CHECK_EQ(tactus_fake_submit_frame(t, id, 60000, 0, flood, flood_count), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    const uint64_t dropped =
        (uint64_t)flood_count -
        (uint64_t)(TACTUS_RING_ORDINARY_LIMIT - 1u);
    CHECK_U64(tact_dropped_count(t), dropped);

    /* Ordinary reserve is full at 1536, but release neutralization fits. */
    tactus_test_clock_set(51000);
    CHECK_EQ(tact_set_capture(t, 0, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

    /* Topology add also survives after the ordinary limit is reached. */
    tactus_device_desc hotplug = {
        .class_flags = TACT_DEVICE_CLASS_KEYBOARD,
        .name = "Hotplug During Flood",
        .controls = &controls[0],
        .control_count = 1,
    };
    uint32_t id2 = 0;
    CHECK_EQ(tactus_fake_add_device(t, &hotplug, &id2), 0);
    CHECK_EQ(id2, 2);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

    const size_t count = tact_drain(t, events, ARRAY_LEN(events));
    CHECK_EQ(count, 1538);
    CHECK(expect_event(&events[0], TACT_EVENT_CONTROL, 0, 1, 1,
                       TACT_ROLE_POINTER_BUTTON_LEFT, 1, 1));
    CHECK_U64(events[0].timestamp_ns, 50000);
    for (size_t i = 0; i < 1535; ++i) {
        CHECK(expect_event(&events[1 + i], TACT_EVENT_AXIS, 0, 1, 2,
                           TACT_ROLE_WHEEL_Y, (int32_t)i, 2));
        CHECK_U64(events[1 + i].timestamp_ns, 60000);
    }
    CHECK(expect_event(&events[1536], TACT_EVENT_CONTROL,
                       TACT_EVENT_FLAG_SYNTHETIC, 1, 1,
                       TACT_ROLE_POINTER_BUTTON_LEFT, 0, 0));
    CHECK_U64(events[1536].timestamp_ns, 51000);
    CHECK(expect_event(&events[1537], TACT_EVENT_DEVICE_ADDED, 0, 2, 0,
                       TACT_ROLE_NONE, 0, 0));
    CHECK_U64(events[1537].timestamp_ns, 51000);
    CHECK_U64(tact_dropped_count(t), dropped);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 0);

    free(flood);
    tact_destroy(t);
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
        if (tactus_fake_add_device(ctx->t, &desc, &id) != 0 || id == 0) {
            atomic_store(&ctx->failed, 1);
            break;
        }
        tactus_frame_entry entry = {
            .control_id = 1,
            .value = (i & 1) ? 1 : 0,
            .flags = 0,
        };
        if (tactus_fake_submit_frame(ctx->t, id, 0, 0, &entry, 1) != 0) {
            atomic_store(&ctx->failed, 1);
            break;
        }
        if (tactus_fake_remove_device(ctx->t, id) != 0) {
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

static int test_concurrent_snapshots(void) {
    tact *t = new_fake();
    CHECK(t != NULL);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    tact_device_list *final_list = tact_load_devices(t);
    CHECK(final_list != NULL && final_list->count == 0);
    tact_unload_devices(final_list);
    CHECK_U64(tact_dropped_count(t), 0);
    tact_destroy(t);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Platform mapping tables                                                  */
/* ------------------------------------------------------------------------- */

typedef struct code_role_case {
    unsigned code;
    tact_control_role role;
} code_role_case;

#if defined(TACTUS_HAS_EVDEV) || defined(TACTUS_HAS_WAYLAND) || \
    defined(TACTUS_HAS_X11)
static const code_role_case linux_key_cases[] = {
    {KEY_A, TACT_ROLE_KEY_A}, {KEY_B, TACT_ROLE_KEY_B},
    {KEY_C, TACT_ROLE_KEY_C}, {KEY_D, TACT_ROLE_KEY_D},
    {KEY_E, TACT_ROLE_KEY_E}, {KEY_F, TACT_ROLE_KEY_F},
    {KEY_G, TACT_ROLE_KEY_G}, {KEY_H, TACT_ROLE_KEY_H},
    {KEY_I, TACT_ROLE_KEY_I}, {KEY_J, TACT_ROLE_KEY_J},
    {KEY_K, TACT_ROLE_KEY_K}, {KEY_L, TACT_ROLE_KEY_L},
    {KEY_M, TACT_ROLE_KEY_M}, {KEY_N, TACT_ROLE_KEY_N},
    {KEY_O, TACT_ROLE_KEY_O}, {KEY_P, TACT_ROLE_KEY_P},
    {KEY_Q, TACT_ROLE_KEY_Q}, {KEY_R, TACT_ROLE_KEY_R},
    {KEY_S, TACT_ROLE_KEY_S}, {KEY_T, TACT_ROLE_KEY_T},
    {KEY_U, TACT_ROLE_KEY_U}, {KEY_V, TACT_ROLE_KEY_V},
    {KEY_W, TACT_ROLE_KEY_W}, {KEY_X, TACT_ROLE_KEY_X},
    {KEY_Y, TACT_ROLE_KEY_Y}, {KEY_Z, TACT_ROLE_KEY_Z},
    {KEY_0, TACT_ROLE_KEY_0}, {KEY_1, TACT_ROLE_KEY_1},
    {KEY_2, TACT_ROLE_KEY_2}, {KEY_3, TACT_ROLE_KEY_3},
    {KEY_4, TACT_ROLE_KEY_4}, {KEY_5, TACT_ROLE_KEY_5},
    {KEY_6, TACT_ROLE_KEY_6}, {KEY_7, TACT_ROLE_KEY_7},
    {KEY_8, TACT_ROLE_KEY_8}, {KEY_9, TACT_ROLE_KEY_9},
    {KEY_F1, TACT_ROLE_KEY_F1}, {KEY_F2, TACT_ROLE_KEY_F2},
    {KEY_F3, TACT_ROLE_KEY_F3}, {KEY_F4, TACT_ROLE_KEY_F4},
    {KEY_F5, TACT_ROLE_KEY_F5}, {KEY_F6, TACT_ROLE_KEY_F6},
    {KEY_F7, TACT_ROLE_KEY_F7}, {KEY_F8, TACT_ROLE_KEY_F8},
    {KEY_F9, TACT_ROLE_KEY_F9}, {KEY_F10, TACT_ROLE_KEY_F10},
    {KEY_F11, TACT_ROLE_KEY_F11}, {KEY_F12, TACT_ROLE_KEY_F12},
    {KEY_ESC, TACT_ROLE_KEY_ESCAPE},
    {KEY_TAB, TACT_ROLE_KEY_TAB},
    {KEY_CAPSLOCK, TACT_ROLE_KEY_CAPS_LOCK},
    {KEY_BACKSPACE, TACT_ROLE_KEY_BACKSPACE},
    {KEY_ENTER, TACT_ROLE_KEY_ENTER},
    {KEY_SPACE, TACT_ROLE_KEY_SPACE},
    {KEY_LEFTSHIFT, TACT_ROLE_KEY_LEFT_SHIFT},
    {KEY_RIGHTSHIFT, TACT_ROLE_KEY_RIGHT_SHIFT},
    {KEY_LEFTCTRL, TACT_ROLE_KEY_LEFT_CONTROL},
    {KEY_RIGHTCTRL, TACT_ROLE_KEY_RIGHT_CONTROL},
    {KEY_LEFTALT, TACT_ROLE_KEY_LEFT_ALT},
    {KEY_RIGHTALT, TACT_ROLE_KEY_RIGHT_ALT},
    {KEY_LEFTMETA, TACT_ROLE_KEY_LEFT_SUPER},
    {KEY_RIGHTMETA, TACT_ROLE_KEY_RIGHT_SUPER},
    {KEY_MINUS, TACT_ROLE_KEY_MINUS},
    {KEY_EQUAL, TACT_ROLE_KEY_EQUAL},
    {KEY_LEFTBRACE, TACT_ROLE_KEY_LEFT_BRACKET},
    {KEY_RIGHTBRACE, TACT_ROLE_KEY_RIGHT_BRACKET},
    {KEY_BACKSLASH, TACT_ROLE_KEY_BACKSLASH},
    {KEY_SEMICOLON, TACT_ROLE_KEY_SEMICOLON},
    {KEY_APOSTROPHE, TACT_ROLE_KEY_APOSTROPHE},
    {KEY_GRAVE, TACT_ROLE_KEY_GRAVE},
    {KEY_COMMA, TACT_ROLE_KEY_COMMA},
    {KEY_DOT, TACT_ROLE_KEY_PERIOD},
    {KEY_SLASH, TACT_ROLE_KEY_SLASH},
    {KEY_INSERT, TACT_ROLE_KEY_INSERT},
    {KEY_DELETE, TACT_ROLE_KEY_DELETE},
    {KEY_HOME, TACT_ROLE_KEY_HOME},
    {KEY_END, TACT_ROLE_KEY_END},
    {KEY_PAGEUP, TACT_ROLE_KEY_PAGE_UP},
    {KEY_PAGEDOWN, TACT_ROLE_KEY_PAGE_DOWN},
    {KEY_UP, TACT_ROLE_KEY_UP},
    {KEY_DOWN, TACT_ROLE_KEY_DOWN},
    {KEY_LEFT, TACT_ROLE_KEY_LEFT},
    {KEY_RIGHT, TACT_ROLE_KEY_RIGHT},
    {KEY_KP0, TACT_ROLE_KEY_KP_0},
    {KEY_KP1, TACT_ROLE_KEY_KP_1},
    {KEY_KP2, TACT_ROLE_KEY_KP_2},
    {KEY_KP3, TACT_ROLE_KEY_KP_3},
    {KEY_KP4, TACT_ROLE_KEY_KP_4},
    {KEY_KP5, TACT_ROLE_KEY_KP_5},
    {KEY_KP6, TACT_ROLE_KEY_KP_6},
    {KEY_KP7, TACT_ROLE_KEY_KP_7},
    {KEY_KP8, TACT_ROLE_KEY_KP_8},
    {KEY_KP9, TACT_ROLE_KEY_KP_9},
    {KEY_KPDOT, TACT_ROLE_KEY_KP_DECIMAL},
    {KEY_KPCOMMA, TACT_ROLE_KEY_KP_DECIMAL},
    {KEY_KPSLASH, TACT_ROLE_KEY_KP_DIVIDE},
    {KEY_KPASTERISK, TACT_ROLE_KEY_KP_MULTIPLY},
    {KEY_KPMINUS, TACT_ROLE_KEY_KP_SUBTRACT},
    {KEY_KPPLUS, TACT_ROLE_KEY_KP_ADD},
    {KEY_KPENTER, TACT_ROLE_KEY_KP_ENTER},
    {KEY_NUMLOCK, TACT_ROLE_KEY_NUM_LOCK},
    {KEY_SYSRQ, TACT_ROLE_KEY_PRINT_SCREEN},
    {KEY_SCROLLLOCK, TACT_ROLE_KEY_SCROLL_LOCK},
    {KEY_PAUSE, TACT_ROLE_KEY_PAUSE},
    {KEY_COMPOSE, TACT_ROLE_KEY_MENU},
    {KEY_MENU, TACT_ROLE_KEY_MENU},
    {KEY_PLAYPAUSE, TACT_ROLE_MEDIA_PLAY_PAUSE},
    {KEY_PLAYCD, TACT_ROLE_MEDIA_PLAY_PAUSE},
    {KEY_PLAY, TACT_ROLE_MEDIA_PLAY_PAUSE},
    {KEY_STOPCD, TACT_ROLE_MEDIA_STOP},
    {KEY_STOP, TACT_ROLE_MEDIA_STOP},
    {KEY_NEXTSONG, TACT_ROLE_MEDIA_NEXT},
    {KEY_PREVIOUSSONG, TACT_ROLE_MEDIA_PREVIOUS},
    {KEY_VOLUMEUP, TACT_ROLE_MEDIA_VOLUME_UP},
    {KEY_VOLUMEDOWN, TACT_ROLE_MEDIA_VOLUME_DOWN},
    {KEY_MUTE, TACT_ROLE_MEDIA_MUTE},
};

static const code_role_case linux_button_cases[] = {
    {BTN_LEFT, TACT_ROLE_POINTER_BUTTON_LEFT},
    {BTN_RIGHT, TACT_ROLE_POINTER_BUTTON_RIGHT},
    {BTN_MIDDLE, TACT_ROLE_POINTER_BUTTON_MIDDLE},
    {BTN_SIDE, TACT_ROLE_POINTER_BUTTON_BACK},
    {BTN_BACK, TACT_ROLE_POINTER_BUTTON_BACK},
    {BTN_EXTRA, TACT_ROLE_POINTER_BUTTON_FORWARD},
    {BTN_FORWARD, TACT_ROLE_POINTER_BUTTON_FORWARD},
};

static int check_linux_table(
    tact_control_role (*key_fn)(unsigned),
    tact_control_role (*button_fn)(unsigned)) {
    for (size_t i = 0; i < ARRAY_LEN(linux_key_cases); ++i) {
        CHECK_EQ(key_fn(linux_key_cases[i].code), linux_key_cases[i].role);
    }
    CHECK_EQ(key_fn(0x2ffu), TACT_ROLE_NONE);
    for (size_t i = 0; i < ARRAY_LEN(linux_button_cases); ++i) {
        CHECK_EQ(button_fn(linux_button_cases[i].code),
                 linux_button_cases[i].role);
    }
    CHECK_EQ(button_fn(0x2ffu), TACT_ROLE_NONE);
    return 0;
}
#endif /* Linux key tables */


static int test_contacts_gestures_text_outputs(void) {
    tact *t = new_fake();
    CHECK(t != NULL);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);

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
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(id, 1);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_contact(t, id, 1234, &begin), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_contact(t, id, 0, &unknown), 0);
    tact_contact_event end = begin;
    end.phase = TACT_CONTACT_PHASE_END;
    CHECK_EQ(tactus_fake_submit_contact(t, id, 0, &end), 0);
    end.phase = TACT_CONTACT_PHASE_UPDATE;
    CHECK_EQ(tactus_fake_submit_contact(t, id, 0, &end), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_submit_gesture(t, id, 2222, &gesture), 0);
    CHECK_EQ(tactus_fake_submit_text(t, id, 3333, 0x1F600u), 0);
    CHECK_EQ(tactus_fake_submit_text(t, id, 4444, 0xD800u), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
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
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tactus_fake_output_count(t), 1);
    {
        uint32_t od = 0, oo = 0, dur = 0;
        int32_t val = 0, high = 0;
        size_t rsize = 0;
        CHECK_EQ(tactus_fake_last_output(
                     t, &od, &oo, &val, &high, &dur, &rsize), 0);
        CHECK_EQ(od, id);
        CHECK_EQ(oo, 1);
        CHECK_EQ(val, 1);
        CHECK_EQ(dur, 0);
        CHECK_EQ(rsize, 0);
    }
    CHECK_EQ(tact_rumble(t, id, -5, 70000, 250), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    {
        uint32_t od = 0, oo = 0, dur = 0;
        int32_t val = 0, high = 0;
        size_t rsize = 0;
        CHECK_EQ(tactus_fake_last_output(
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
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tactus_fake_output_count(t), 3);
    {
        size_t rsize = 0;
        CHECK_EQ(tactus_fake_last_output(
                     t, NULL, NULL, NULL, NULL, NULL, &rsize), 0);
        CHECK_EQ(rsize, 8);
    }

    /* Capture loss turns active contacts into synthetic cancels. */
    tact_contact_event second = begin;
    second.contact_id = 8;
    second.phase = TACT_CONTACT_PHASE_BEGIN;
    CHECK_EQ(tactus_fake_submit_contact(t, id, 0, &second), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK_EQ(tact_set_capture(t, 0, 0), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    CHECK(events[0].type == TACT_EVENT_CONTACT);
    CHECK(events[0].flags == TACT_EVENT_FLAG_SYNTHETIC);
    CHECK_EQ(events[0].data.contact.contact_id, 8);
    CHECK_EQ(events[0].data.contact.phase, TACT_CONTACT_PHASE_CANCEL);

    CHECK(tact_gamepad_button_label(
              TACT_ROLE_GAMEPAD_SOUTH, TACT_GAMEPAD_LAYOUT_XBOX) &&
          strcmp(tact_gamepad_button_label(
              TACT_ROLE_GAMEPAD_SOUTH, TACT_GAMEPAD_LAYOUT_XBOX),
              "A") == 0);
    CHECK(strcmp(tact_gamepad_button_label(
              TACT_ROLE_GAMEPAD_EAST, TACT_GAMEPAD_LAYOUT_PLAYSTATION),
              "Circle") == 0);
    CHECK(strcmp(tact_gamepad_button_label(
              TACT_ROLE_GAMEPAD_SOUTH, TACT_GAMEPAD_LAYOUT_NINTENDO),
              "B") == 0);
    CHECK(strcmp(tact_gamepad_button_label(
              TACT_ROLE_GAMEPAD_DPAD_UP, TACT_GAMEPAD_LAYOUT_GENERIC),
              "D-Pad Up") == 0);
    CHECK(tact_gamepad_button_label(
              TACT_ROLE_KEY_A, TACT_GAMEPAD_LAYOUT_XBOX) == NULL);

    tact_destroy(t);
    return 0;
}

static int test_output_validation(void) {
    tact *t = new_fake();
    CHECK(t != NULL);
    CHECK_EQ(tact_set_capture(t, 1, 1), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    const tactus_device_desc desc = {
        .class_flags = TACT_DEVICE_CLASS_GAMEPAD,
        .vendor_id = 0x1234,
        .product_id = 0x0001,
        .name = "No Outputs",
    };
    uint32_t id = 0;
    CHECK_EQ(tactus_fake_add_device(t, &desc, &id), 0);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    tact_event events[4];
    CHECK_EQ(tact_drain(t, events, ARRAY_LEN(events)), 1);
    const uint8_t report[2] = {1, 2};
    CHECK_EQ(tact_set_output(t, id, 1, 1), -1);
    CHECK_EQ(tact_rumble(t, id, 1, 1, 10), -1);
    CHECK_EQ(tact_send_output_report(t, id, 1, report, sizeof(report)), -1);
    CHECK_EQ(tactus_fake_barrier(t, 0), 0);
    CHECK_EQ(tactus_fake_output_count(t), 0);
    tact_destroy(t);
    return 0;
}

#ifdef TACTUS_HAS_EVDEV
static int test_evdev_mapping(void) {
    if (check_linux_table(
            tactus_evdev_keycode_to_role, tactus_evdev_button_to_role) != 0) {
        return 1;
    }

    static const code_role_case gamepad_cases[] = {
        {BTN_SOUTH, TACT_ROLE_GAMEPAD_SOUTH},
        {BTN_EAST, TACT_ROLE_GAMEPAD_EAST},
        {BTN_WEST, TACT_ROLE_GAMEPAD_WEST},
        {BTN_NORTH, TACT_ROLE_GAMEPAD_NORTH},
        {BTN_DPAD_UP, TACT_ROLE_GAMEPAD_DPAD_UP},
        {BTN_DPAD_DOWN, TACT_ROLE_GAMEPAD_DPAD_DOWN},
        {BTN_DPAD_LEFT, TACT_ROLE_GAMEPAD_DPAD_LEFT},
        {BTN_DPAD_RIGHT, TACT_ROLE_GAMEPAD_DPAD_RIGHT},
        {BTN_TL, TACT_ROLE_GAMEPAD_LEFT_SHOULDER},
        {BTN_TR, TACT_ROLE_GAMEPAD_RIGHT_SHOULDER},
        {BTN_TL2, TACT_ROLE_GAMEPAD_LEFT_TRIGGER},
        {BTN_TR2, TACT_ROLE_GAMEPAD_RIGHT_TRIGGER},
        {BTN_THUMBL, TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON},
        {BTN_THUMBR, TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON},
        {BTN_START, TACT_ROLE_GAMEPAD_START},
        {BTN_SELECT, TACT_ROLE_GAMEPAD_SELECT},
        {BTN_MODE, TACT_ROLE_GAMEPAD_HOME},
    };
    for (size_t i = 0; i < ARRAY_LEN(gamepad_cases); ++i) {
        CHECK_EQ(tactus_evdev_gamepad_button_to_role(
                     gamepad_cases[i].code), gamepad_cases[i].role);
    }
    CHECK_EQ(tactus_evdev_gamepad_button_to_role(BTN_LEFT),
             TACT_ROLE_NONE);
    CHECK_EQ(tactus_evdev_gamepad_button_to_role(KEY_A),
             TACT_ROLE_NONE);
    CHECK_EQ(tactus_evdev_gamepad_button_to_role(0x2ffu),
             TACT_ROLE_NONE);

    static const struct {
        unsigned code;
        uint32_t usage;
    } hid_cases[] = {
        {KEY_A, 0x04u}, {KEY_Z, 0x1Du},
        {KEY_1, 0x1Eu}, {KEY_9, 0x26u}, {KEY_0, 0x27u},
        {KEY_F1, 0x3Au}, {KEY_F12, 0x45u},
        {KEY_ENTER, 0x28u}, {KEY_ESC, 0x29u},
        {KEY_BACKSPACE, 0x2Au}, {KEY_TAB, 0x2Bu},
        {KEY_SPACE, 0x2Cu}, {KEY_MINUS, 0x2Du}, {KEY_EQUAL, 0x2Eu},
        {KEY_LEFTBRACE, 0x2Fu}, {KEY_RIGHTBRACE, 0x30u},
        {KEY_BACKSLASH, 0x31u}, {KEY_SEMICOLON, 0x33u},
        {KEY_APOSTROPHE, 0x34u}, {KEY_GRAVE, 0x35u},
        {KEY_COMMA, 0x36u}, {KEY_DOT, 0x37u}, {KEY_SLASH, 0x38u},
        {KEY_CAPSLOCK, 0x39u}, {KEY_SYSRQ, 0x46u},
        {KEY_SCROLLLOCK, 0x47u}, {KEY_PAUSE, 0x48u},
        {KEY_INSERT, 0x49u}, {KEY_HOME, 0x4Au},
        {KEY_PAGEUP, 0x4Bu}, {KEY_DELETE, 0x4Cu},
        {KEY_END, 0x4Du}, {KEY_PAGEDOWN, 0x4Eu},
        {KEY_RIGHT, 0x4Fu}, {KEY_LEFT, 0x50u},
        {KEY_DOWN, 0x51u}, {KEY_UP, 0x52u},
        {KEY_NUMLOCK, 0x53u}, {KEY_KPSLASH, 0x54u},
        {KEY_KPASTERISK, 0x55u}, {KEY_KPMINUS, 0x56u},
        {KEY_KPPLUS, 0x57u}, {KEY_KPENTER, 0x58u},
        {KEY_KP1, 0x59u}, {KEY_KP2, 0x5Au}, {KEY_KP3, 0x5Bu},
        {KEY_KP4, 0x5Cu}, {KEY_KP5, 0x5Du}, {KEY_KP6, 0x5Eu},
        {KEY_KP7, 0x5Fu}, {KEY_KP8, 0x60u}, {KEY_KP9, 0x61u},
        {KEY_KP0, 0x62u}, {KEY_KPDOT, 0x63u},
        {KEY_KPCOMMA, 0x85u}, {KEY_102ND, 0x64u},
        {KEY_COMPOSE, 0x65u}, {KEY_MENU, 0x65u},
        {KEY_KPEQUAL, 0x67u},
        {KEY_LEFTCTRL, 0xE0u}, {KEY_LEFTSHIFT, 0xE1u},
        {KEY_LEFTALT, 0xE2u}, {KEY_LEFTMETA, 0xE3u},
        {KEY_RIGHTCTRL, 0xE4u}, {KEY_RIGHTSHIFT, 0xE5u},
        {KEY_RIGHTALT, 0xE6u}, {KEY_RIGHTMETA, 0xE7u},
    };
    for (size_t i = 0; i < ARRAY_LEN(hid_cases); ++i) {
        CHECK_EQ(tactus_evdev_keycode_to_hid_usage(hid_cases[i].code),
                 hid_cases[i].usage);
    }
    static const unsigned letter_codes[26] = {
        KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
        KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
        KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
    };
    for (unsigned i = 0; i < 26u; ++i) {
        CHECK_EQ(tactus_evdev_keycode_to_hid_usage(letter_codes[i]),
                 0x04u + i);
    }
    static const unsigned fkey_codes[12] = {
        KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
        KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
    };
    for (unsigned i = 0; i < 12u; ++i) {
        CHECK_EQ(tactus_evdev_keycode_to_hid_usage(fkey_codes[i]),
                 0x3Au + i);
    }
    CHECK_EQ(tactus_evdev_keycode_to_hid_usage(KEY_PLAYPAUSE), 0u);
    CHECK_EQ(tactus_evdev_keycode_to_hid_usage(0x2ffu), 0u);

    static const struct {
        unsigned code;
        uint32_t usage;
    } media_hid_cases[] = {
        {KEY_PLAYPAUSE, 0xCDu}, {KEY_PLAYCD, 0xCDu}, {KEY_PLAY, 0xCDu},
        {KEY_STOPCD, 0xB7u}, {KEY_STOP, 0xB7u},
        {KEY_NEXTSONG, 0xB5u}, {KEY_PREVIOUSSONG, 0xB6u},
        {KEY_VOLUMEUP, 0xE9u}, {KEY_VOLUMEDOWN, 0xEAu},
        {KEY_MUTE, 0xE2u},
    };
    for (size_t i = 0; i < ARRAY_LEN(media_hid_cases); ++i) {
        CHECK_EQ(tactus_evdev_media_keycode_to_hid_usage(
                     media_hid_cases[i].code), media_hid_cases[i].usage);
    }
    CHECK_EQ(tactus_evdev_media_keycode_to_hid_usage(KEY_A), 0u);
    CHECK_EQ(tactus_evdev_media_keycode_to_hid_usage(0x2ffu), 0u);
    return 0;
}
#endif

#ifdef TACTUS_HAS_WAYLAND
static int test_wayland_mapping(void) {
    for (size_t i = 0; i < ARRAY_LEN(linux_key_cases); ++i) {
        CHECK_EQ(tactus_wayland_keycode_to_role(linux_key_cases[i].code),
                 linux_key_cases[i].role);
    }
    CHECK_EQ(tactus_wayland_keycode_to_role(0x2ffu), TACT_ROLE_NONE);
    return 0;
}
#endif

#ifdef TACTUS_HAS_X11
static int test_x11_mapping(void) {
    CHECK_EQ(tactus_x11_keycode_to_role(0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_x11_keycode_to_role(7), TACT_ROLE_NONE);
    for (size_t i = 0; i < ARRAY_LEN(linux_key_cases); ++i) {
        CHECK_EQ(tactus_x11_keycode_to_role(linux_key_cases[i].code + 8u),
                 linux_key_cases[i].role);
    }
    CHECK_EQ(tactus_x11_keycode_to_role(0x2ffu + 8u), TACT_ROLE_NONE);

    CHECK_EQ(tactus_x11_button_to_role(1), TACT_ROLE_POINTER_BUTTON_LEFT);
    CHECK_EQ(tactus_x11_button_to_role(2), TACT_ROLE_POINTER_BUTTON_MIDDLE);
    CHECK_EQ(tactus_x11_button_to_role(3), TACT_ROLE_POINTER_BUTTON_RIGHT);
    CHECK_EQ(tactus_x11_button_to_role(8), TACT_ROLE_POINTER_BUTTON_BACK);
    CHECK_EQ(tactus_x11_button_to_role(9),
             TACT_ROLE_POINTER_BUTTON_FORWARD);
    CHECK_EQ(tactus_x11_button_to_role(0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_x11_button_to_role(4), TACT_ROLE_NONE);
    CHECK_EQ(tactus_x11_button_to_role(7), TACT_ROLE_NONE);
    CHECK_EQ(tactus_x11_button_to_role(10), TACT_ROLE_NONE);

    int32_t v = 999;
    int32_t h = 999;
    CHECK_EQ(tactus_x11_button_to_wheel(4, &v, &h), 1);
    CHECK_EQ(v, 120);
    CHECK_EQ(h, 0);
    v = 999;
    h = 999;
    CHECK_EQ(tactus_x11_button_to_wheel(5, &v, &h), 1);
    CHECK_EQ(v, -120);
    CHECK_EQ(h, 0);
    v = 999;
    h = 999;
    CHECK_EQ(tactus_x11_button_to_wheel(6, &v, &h), 1);
    CHECK_EQ(v, 0);
    CHECK_EQ(h, -120);
    v = 999;
    h = 999;
    CHECK_EQ(tactus_x11_button_to_wheel(7, &v, &h), 1);
    CHECK_EQ(v, 0);
    CHECK_EQ(h, 120);
    CHECK_EQ(tactus_x11_button_to_wheel(4, NULL, NULL), 1);
    v = 55;
    h = 66;
    CHECK_EQ(tactus_x11_button_to_wheel(3, &v, &h), 0);
    CHECK_EQ(v, 55);
    CHECK_EQ(h, 66);
    return 0;
}
#endif

#ifdef TACTUS_HAS_WIN32
typedef struct raw_key_case {
    unsigned vkey;
    unsigned make_code;
    unsigned flags;
    tact_control_role role;
} raw_key_case;

static int test_win32_mapping(void) {
    enum {
        T_RI_KEY_E0 = 0x0002u,
        T_RI_MOUSE_LEFT_DOWN = 0x0001u,
        T_RI_MOUSE_LEFT_UP = 0x0002u,
        T_RI_MOUSE_RIGHT_DOWN = 0x0004u,
        T_RI_MOUSE_RIGHT_UP = 0x0008u,
        T_RI_MOUSE_MIDDLE_DOWN = 0x0010u,
        T_RI_MOUSE_MIDDLE_UP = 0x0020u,
        T_RI_MOUSE_4_DOWN = 0x0040u,
        T_RI_MOUSE_4_UP = 0x0080u,
        T_RI_MOUSE_5_DOWN = 0x0100u,
        T_RI_MOUSE_5_UP = 0x0200u,
    };
    const code_role_case buttons[] = {
        {T_RI_MOUSE_LEFT_DOWN, TACT_ROLE_POINTER_BUTTON_LEFT},
        {T_RI_MOUSE_LEFT_UP, TACT_ROLE_POINTER_BUTTON_LEFT},
        {T_RI_MOUSE_RIGHT_DOWN, TACT_ROLE_POINTER_BUTTON_RIGHT},
        {T_RI_MOUSE_RIGHT_UP, TACT_ROLE_POINTER_BUTTON_RIGHT},
        {T_RI_MOUSE_MIDDLE_DOWN, TACT_ROLE_POINTER_BUTTON_MIDDLE},
        {T_RI_MOUSE_MIDDLE_UP, TACT_ROLE_POINTER_BUTTON_MIDDLE},
        {T_RI_MOUSE_4_DOWN, TACT_ROLE_POINTER_BUTTON_BACK},
        {T_RI_MOUSE_4_UP, TACT_ROLE_POINTER_BUTTON_BACK},
        {T_RI_MOUSE_5_DOWN, TACT_ROLE_POINTER_BUTTON_FORWARD},
        {T_RI_MOUSE_5_UP, TACT_ROLE_POINTER_BUTTON_FORWARD},
    };
    for (size_t i = 0; i < ARRAY_LEN(buttons); ++i) {
        CHECK_EQ(tactus_win32_mouse_button_to_role(buttons[i].code),
                 buttons[i].role);
    }
    CHECK_EQ(tactus_win32_mouse_button_to_role(0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_win32_mouse_button_to_role(0x8000u), TACT_ROLE_NONE);

    const raw_key_case keys[] = {
        {'A', 0x1E, 0, TACT_ROLE_KEY_A},
        {'Z', 0x2C, 0, TACT_ROLE_KEY_Z},
        {'0', 0x0B, 0, TACT_ROLE_KEY_0},
        {'9', 0x0A, 0, TACT_ROLE_KEY_9},
        {VK_F1, 0x3B, 0, TACT_ROLE_KEY_F1},
        {VK_F12, 0x58, 0, TACT_ROLE_KEY_F12},
        {VK_ESCAPE, 0x01, 0, TACT_ROLE_KEY_ESCAPE},
        {VK_TAB, 0x0F, 0, TACT_ROLE_KEY_TAB},
        {VK_CAPITAL, 0x3A, 0, TACT_ROLE_KEY_CAPS_LOCK},
        {VK_BACK, 0x0E, 0, TACT_ROLE_KEY_BACKSPACE},
        {VK_RETURN, 0x1C, 0, TACT_ROLE_KEY_ENTER},
        {VK_RETURN, 0x1C, T_RI_KEY_E0, TACT_ROLE_KEY_KP_ENTER},
        {VK_SPACE, 0x39, 0, TACT_ROLE_KEY_SPACE},
        {VK_SHIFT, 0x2A, 0, TACT_ROLE_KEY_LEFT_SHIFT},
        {VK_SHIFT, 0x36, 0, TACT_ROLE_KEY_RIGHT_SHIFT},
        {VK_CONTROL, 0x1D, 0, TACT_ROLE_KEY_LEFT_CONTROL},
        {VK_CONTROL, 0x1D, T_RI_KEY_E0, TACT_ROLE_KEY_RIGHT_CONTROL},
        {VK_MENU, 0x38, 0, TACT_ROLE_KEY_LEFT_ALT},
        {VK_MENU, 0x38, T_RI_KEY_E0, TACT_ROLE_KEY_RIGHT_ALT},
        {VK_LWIN, 0x5B, T_RI_KEY_E0, TACT_ROLE_KEY_LEFT_SUPER},
        {VK_RWIN, 0x5C, T_RI_KEY_E0, TACT_ROLE_KEY_RIGHT_SUPER},
        {VK_OEM_MINUS, 0x0C, 0, TACT_ROLE_KEY_MINUS},
        {VK_OEM_PLUS, 0x0D, 0, TACT_ROLE_KEY_EQUAL},
        {VK_OEM_4, 0x1A, 0, TACT_ROLE_KEY_LEFT_BRACKET},
        {VK_OEM_6, 0x1B, 0, TACT_ROLE_KEY_RIGHT_BRACKET},
        {VK_OEM_5, 0x2B, 0, TACT_ROLE_KEY_BACKSLASH},
        {VK_OEM_102, 0x56, 0, TACT_ROLE_KEY_BACKSLASH},
        {VK_OEM_1, 0x27, 0, TACT_ROLE_KEY_SEMICOLON},
        {VK_OEM_7, 0x28, 0, TACT_ROLE_KEY_APOSTROPHE},
        {VK_OEM_3, 0x29, 0, TACT_ROLE_KEY_GRAVE},
        {VK_OEM_COMMA, 0x33, 0, TACT_ROLE_KEY_COMMA},
        {VK_OEM_PERIOD, 0x34, 0, TACT_ROLE_KEY_PERIOD},
        {VK_OEM_2, 0x35, 0, TACT_ROLE_KEY_SLASH},
        {VK_INSERT, 0x52, T_RI_KEY_E0, TACT_ROLE_KEY_INSERT},
        {VK_DELETE, 0x53, T_RI_KEY_E0, TACT_ROLE_KEY_DELETE},
        {VK_HOME, 0x47, T_RI_KEY_E0, TACT_ROLE_KEY_HOME},
        {VK_END, 0x4F, T_RI_KEY_E0, TACT_ROLE_KEY_END},
        {VK_PRIOR, 0x49, T_RI_KEY_E0, TACT_ROLE_KEY_PAGE_UP},
        {VK_NEXT, 0x51, T_RI_KEY_E0, TACT_ROLE_KEY_PAGE_DOWN},
        {VK_UP, 0x48, T_RI_KEY_E0, TACT_ROLE_KEY_UP},
        {VK_DOWN, 0x50, T_RI_KEY_E0, TACT_ROLE_KEY_DOWN},
        {VK_LEFT, 0x4B, T_RI_KEY_E0, TACT_ROLE_KEY_LEFT},
        {VK_RIGHT, 0x4D, T_RI_KEY_E0, TACT_ROLE_KEY_RIGHT},
        {VK_INSERT, 0x99, 0, TACT_ROLE_KEY_INSERT},
        {VK_END, 0x99, 0, TACT_ROLE_KEY_END},
        {VK_NUMPAD0, 0x99, 0, TACT_ROLE_KEY_KP_0},
        {VK_NUMPAD1, 0x99, 0, TACT_ROLE_KEY_KP_1},
        {VK_NUMPAD2, 0x99, 0, TACT_ROLE_KEY_KP_2},
        {VK_NUMPAD3, 0x99, 0, TACT_ROLE_KEY_KP_3},
        {VK_NUMPAD4, 0x99, 0, TACT_ROLE_KEY_KP_4},
        {VK_NUMPAD5, 0x99, 0, TACT_ROLE_KEY_KP_5},
        {VK_NUMPAD6, 0x99, 0, TACT_ROLE_KEY_KP_6},
        {VK_NUMPAD7, 0x99, 0, TACT_ROLE_KEY_KP_7},
        {VK_NUMPAD8, 0x99, 0, TACT_ROLE_KEY_KP_8},
        {VK_NUMPAD9, 0x99, 0, TACT_ROLE_KEY_KP_9},
        {VK_DECIMAL, 0x99, 0, TACT_ROLE_KEY_KP_DECIMAL},
        {VK_DIVIDE, 0x99, 0, TACT_ROLE_KEY_KP_DIVIDE},
        {VK_MULTIPLY, 0x99, 0, TACT_ROLE_KEY_KP_MULTIPLY},
        {VK_SUBTRACT, 0x99, 0, TACT_ROLE_KEY_KP_SUBTRACT},
        {VK_ADD, 0x99, 0, TACT_ROLE_KEY_KP_ADD},
        {VK_NUMLOCK, 0x45, 0, TACT_ROLE_KEY_NUM_LOCK},
        {VK_SNAPSHOT, 0x37, T_RI_KEY_E0, TACT_ROLE_KEY_PRINT_SCREEN},
        {VK_SCROLL, 0x46, 0, TACT_ROLE_KEY_SCROLL_LOCK},
        {VK_PAUSE, 0x45, 0, TACT_ROLE_KEY_PAUSE},
        {VK_APPS, 0x5D, T_RI_KEY_E0, TACT_ROLE_KEY_MENU},
        {0xFFu, 0x99, 0, TACT_ROLE_NONE},
    };
    for (size_t i = 0; i < ARRAY_LEN(keys); ++i) {
        CHECK_EQ(tactus_win32_raw_key_role(
                     keys[i].vkey, keys[i].make_code, keys[i].flags),
                 keys[i].role);
    }

    /* NumLock-off scan codes disambiguate keypad from navigation keys. */
    const code_role_case scan_codes[] = {
        {0x52, TACT_ROLE_KEY_KP_0},
        {0x4F, TACT_ROLE_KEY_KP_1},
        {0x50, TACT_ROLE_KEY_KP_2},
        {0x51, TACT_ROLE_KEY_KP_3},
        {0x4B, TACT_ROLE_KEY_KP_4},
        {0x4C, TACT_ROLE_KEY_KP_5},
        {0x4D, TACT_ROLE_KEY_KP_6},
        {0x47, TACT_ROLE_KEY_KP_7},
        {0x48, TACT_ROLE_KEY_KP_8},
        {0x49, TACT_ROLE_KEY_KP_9},
        {0x53, TACT_ROLE_KEY_KP_DECIMAL},
        {0x37, TACT_ROLE_KEY_KP_MULTIPLY},
        {0x4A, TACT_ROLE_KEY_KP_SUBTRACT},
        {0x4E, TACT_ROLE_KEY_KP_ADD},
    };
    for (size_t i = 0; i < ARRAY_LEN(scan_codes); ++i) {
        CHECK_EQ(tactus_win32_raw_key_role(0, scan_codes[i].code, 0),
                 scan_codes[i].role);
    }
    CHECK_EQ(tactus_win32_raw_key_role(VK_DIVIDE, 0x35, T_RI_KEY_E0),
             TACT_ROLE_KEY_KP_DIVIDE);
    CHECK_EQ(tactus_win32_raw_key_role(VK_END, 0x4F, T_RI_KEY_E0),
             TACT_ROLE_KEY_END);
    CHECK_EQ(tactus_win32_raw_key_role(VK_END, 0x4F, 0),
             TACT_ROLE_KEY_KP_1);
    return 0;
}
#endif

#ifdef TACTUS_HAS_MACOS
static int test_macos_mapping(void) {
    for (uint32_t i = 0; i < 26; ++i) {
        CHECK_EQ(tactus_macos_hid_usage_to_role(0x04u + i),
                 (tact_control_role)(TACT_ROLE_KEY_A + i));
    }
    for (uint32_t i = 0; i < 12; ++i) {
        CHECK_EQ(tactus_macos_hid_usage_to_role(0x3Au + i),
                 (tact_control_role)(TACT_ROLE_KEY_F1 + i));
    }
    const code_role_case usages[] = {
        {0x1E, TACT_ROLE_KEY_1}, {0x1F, TACT_ROLE_KEY_2},
        {0x20, TACT_ROLE_KEY_3}, {0x21, TACT_ROLE_KEY_4},
        {0x22, TACT_ROLE_KEY_5}, {0x23, TACT_ROLE_KEY_6},
        {0x24, TACT_ROLE_KEY_7}, {0x25, TACT_ROLE_KEY_8},
        {0x26, TACT_ROLE_KEY_9}, {0x27, TACT_ROLE_KEY_0},
        {0x28, TACT_ROLE_KEY_ENTER}, {0x29, TACT_ROLE_KEY_ESCAPE},
        {0x2A, TACT_ROLE_KEY_BACKSPACE}, {0x2B, TACT_ROLE_KEY_TAB},
        {0x2C, TACT_ROLE_KEY_SPACE}, {0x2D, TACT_ROLE_KEY_MINUS},
        {0x2E, TACT_ROLE_KEY_EQUAL},
        {0x2F, TACT_ROLE_KEY_LEFT_BRACKET},
        {0x30, TACT_ROLE_KEY_RIGHT_BRACKET},
        {0x31, TACT_ROLE_KEY_BACKSLASH},
        {0x32, TACT_ROLE_NONE},
        {0x33, TACT_ROLE_KEY_SEMICOLON},
        {0x34, TACT_ROLE_KEY_APOSTROPHE},
        {0x35, TACT_ROLE_KEY_GRAVE}, {0x36, TACT_ROLE_KEY_COMMA},
        {0x37, TACT_ROLE_KEY_PERIOD}, {0x38, TACT_ROLE_KEY_SLASH},
        {0x39, TACT_ROLE_KEY_CAPS_LOCK},
        {0x46, TACT_ROLE_KEY_PRINT_SCREEN},
        {0x47, TACT_ROLE_KEY_SCROLL_LOCK},
        {0x48, TACT_ROLE_KEY_PAUSE}, {0x49, TACT_ROLE_KEY_INSERT},
        {0x4A, TACT_ROLE_KEY_HOME}, {0x4B, TACT_ROLE_KEY_PAGE_UP},
        {0x4C, TACT_ROLE_KEY_DELETE}, {0x4D, TACT_ROLE_KEY_END},
        {0x4E, TACT_ROLE_KEY_PAGE_DOWN},
        {0x4F, TACT_ROLE_KEY_RIGHT}, {0x50, TACT_ROLE_KEY_LEFT},
        {0x51, TACT_ROLE_KEY_DOWN}, {0x52, TACT_ROLE_KEY_UP},
        {0x53, TACT_ROLE_KEY_NUM_LOCK},
        {0x54, TACT_ROLE_KEY_KP_DIVIDE},
        {0x55, TACT_ROLE_KEY_KP_MULTIPLY},
        {0x56, TACT_ROLE_KEY_KP_SUBTRACT},
        {0x57, TACT_ROLE_KEY_KP_ADD},
        {0x58, TACT_ROLE_KEY_KP_ENTER},
        {0x59, TACT_ROLE_KEY_KP_1}, {0x5A, TACT_ROLE_KEY_KP_2},
        {0x5B, TACT_ROLE_KEY_KP_3}, {0x5C, TACT_ROLE_KEY_KP_4},
        {0x5D, TACT_ROLE_KEY_KP_5}, {0x5E, TACT_ROLE_KEY_KP_6},
        {0x5F, TACT_ROLE_KEY_KP_7}, {0x60, TACT_ROLE_KEY_KP_8},
        {0x61, TACT_ROLE_KEY_KP_9}, {0x62, TACT_ROLE_KEY_KP_0},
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
        {0x00, TACT_ROLE_NONE}, {0x03, TACT_ROLE_NONE},
        {0x66, TACT_ROLE_NONE}, {0xE8, TACT_ROLE_NONE},
    };
    for (size_t i = 0; i < ARRAY_LEN(usages); ++i) {
        CHECK_EQ(tactus_macos_hid_usage_to_role(usages[i].code),
                 usages[i].role);
    }
    CHECK_EQ(tactus_macos_hid_button_to_role(1),
             TACT_ROLE_POINTER_BUTTON_LEFT);
    CHECK_EQ(tactus_macos_hid_button_to_role(2),
             TACT_ROLE_POINTER_BUTTON_RIGHT);
    CHECK_EQ(tactus_macos_hid_button_to_role(3),
             TACT_ROLE_POINTER_BUTTON_MIDDLE);
    CHECK_EQ(tactus_macos_hid_button_to_role(4),
             TACT_ROLE_POINTER_BUTTON_BACK);
    CHECK_EQ(tactus_macos_hid_button_to_role(5),
             TACT_ROLE_POINTER_BUTTON_FORWARD);
    CHECK_EQ(tactus_macos_hid_button_to_role(0), TACT_ROLE_NONE);
    CHECK_EQ(tactus_macos_hid_button_to_role(6), TACT_ROLE_NONE);
    return 0;
}
#endif

/* ------------------------------------------------------------------------- */
/* Test runner                                                               */
/* ------------------------------------------------------------------------- */

typedef struct test_entry {
    const char *name;
    int (*run)(void);
} test_entry;

int main(void) {
    const test_entry tests[] = {
        {"constants_and_helpers", test_constants_and_helpers},
        {"normalize_axis", test_normalize_axis},
        {"hid_helpers", test_hid_helpers},
        {"hid_usage_mapping", test_hid_usage_mapping},
        {"clock", test_clock},
        {"backend_selection", test_backend_selection},
        {"backend_fallback", test_backend_fallback},
        {"synthetic_8khz_stress", test_synthetic_8khz_stress},
        {"timestamp_metadata", test_timestamp_metadata},
        {"ring", test_ring},
        {"ring_telemetry", test_ring_telemetry},
        {"device_snapshots", test_device_snapshots},
        {"removal_rules", test_removal_rules},
        {"deferred_registration", test_deferred_registration},
        {"normalization_and_frames", test_normalization_and_frames},
        {"capture_and_resync", test_capture_and_resync},
        {"capture_rapid_reentry", test_capture_rapid_reentry},
        {"contacts_gestures_text_outputs", test_contacts_gestures_text_outputs},
        {"output_validation", test_output_validation},
        {"reserve_end_to_end", test_reserve_end_to_end},
        {"concurrent_snapshots", test_concurrent_snapshots},
#ifdef TACTUS_HAS_EVDEV
        {"evdev_mapping", test_evdev_mapping},
#endif
#ifdef TACTUS_HAS_WAYLAND
        {"wayland_mapping", test_wayland_mapping},
#endif
#ifdef TACTUS_HAS_X11
        {"x11_mapping", test_x11_mapping},
#endif
#ifdef TACTUS_HAS_WIN32
        {"win32_mapping", test_win32_mapping},
#endif
#ifdef TACTUS_HAS_MACOS
        {"macos_mapping", test_macos_mapping},
#endif
    };

    int failed = 0;
    for (size_t i = 0; i < ARRAY_LEN(tests); ++i) {
        const int rc = tests[i].run();
        if (rc != 0) {
            fprintf(stderr, "test %s failed\n", tests[i].name);
            ++failed;
        } else {
            printf("ok %s\n", tests[i].name);
        }
    }
    if (failed != 0) {
        fprintf(stderr, "%d test group(s) failed\n", failed);
        return 1;
    }
    printf("all %zu test groups passed\n", ARRAY_LEN(tests));
    return 0;
}
