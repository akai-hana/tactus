/* SPDX-License-Identifier: MPL-2.0 */
/* Platform key/button/control mapping table tests. */

#include "test_tactus_common.h"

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

#ifdef TACTUS_HAS_EVDEV
int test_evdev_mapping(void) {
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
int test_wayland_mapping(void) {
    for (size_t i = 0; i < ARRAY_LEN(linux_key_cases); ++i) {
        CHECK_EQ(tactus_wayland_keycode_to_role(linux_key_cases[i].code),
                 linux_key_cases[i].role);
    }
    CHECK_EQ(tactus_wayland_keycode_to_role(0x2ffu), TACT_ROLE_NONE);
    return 0;
}
#endif

#ifdef TACTUS_HAS_X11
int test_x11_mapping(void) {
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

int test_win32_mapping(void) {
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
int test_macos_mapping(void) {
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
