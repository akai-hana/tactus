/* SPDX-License-Identifier: MPL-2.0 */
/* Shared Linux evdev key/button to physical Tactus role mapping (internal,
 * not installed). Layout independent: Linux input codes identify physical
 * controls and never pass through keyboard layout translation. */
#ifndef TACTUS_LINUX_MAP_H
#define TACTUS_LINUX_MAP_H

#include "tactus.h"

#include <linux/input-event-codes.h>

static inline tact_control_role tactus_linux_button_to_role(unsigned button) {
    switch (button) {
        case BTN_LEFT: return TACT_ROLE_POINTER_BUTTON_LEFT;
        case BTN_RIGHT: return TACT_ROLE_POINTER_BUTTON_RIGHT;
        case BTN_MIDDLE: return TACT_ROLE_POINTER_BUTTON_MIDDLE;
        case BTN_SIDE:
        case BTN_BACK: return TACT_ROLE_POINTER_BUTTON_BACK;
        case BTN_EXTRA:
        case BTN_FORWARD: return TACT_ROLE_POINTER_BUTTON_FORWARD;
        default: return TACT_ROLE_NONE;
    }
}

typedef struct tactus_linux_key_entry {
    unsigned code;
    tact_control_role role;
    uint32_t hid_usage;
    int media;
} tactus_linux_key_entry;

/* Single source of truth for physical Linux key identity and HID usage. */
static const tactus_linux_key_entry tactus_linux_keys[] = {
    { KEY_A, TACT_ROLE_KEY_A, 0x04u, 0 },
    { KEY_B, TACT_ROLE_KEY_B, 0x05u, 0 },
    { KEY_C, TACT_ROLE_KEY_C, 0x06u, 0 },
    { KEY_D, TACT_ROLE_KEY_D, 0x07u, 0 },
    { KEY_E, TACT_ROLE_KEY_E, 0x08u, 0 },
    { KEY_F, TACT_ROLE_KEY_F, 0x09u, 0 },
    { KEY_G, TACT_ROLE_KEY_G, 0x0Au, 0 },
    { KEY_H, TACT_ROLE_KEY_H, 0x0Bu, 0 },
    { KEY_I, TACT_ROLE_KEY_I, 0x0Cu, 0 },
    { KEY_J, TACT_ROLE_KEY_J, 0x0Du, 0 },
    { KEY_K, TACT_ROLE_KEY_K, 0x0Eu, 0 },
    { KEY_L, TACT_ROLE_KEY_L, 0x0Fu, 0 },
    { KEY_M, TACT_ROLE_KEY_M, 0x10u, 0 },
    { KEY_N, TACT_ROLE_KEY_N, 0x11u, 0 },
    { KEY_O, TACT_ROLE_KEY_O, 0x12u, 0 },
    { KEY_P, TACT_ROLE_KEY_P, 0x13u, 0 },
    { KEY_Q, TACT_ROLE_KEY_Q, 0x14u, 0 },
    { KEY_R, TACT_ROLE_KEY_R, 0x15u, 0 },
    { KEY_S, TACT_ROLE_KEY_S, 0x16u, 0 },
    { KEY_T, TACT_ROLE_KEY_T, 0x17u, 0 },
    { KEY_U, TACT_ROLE_KEY_U, 0x18u, 0 },
    { KEY_V, TACT_ROLE_KEY_V, 0x19u, 0 },
    { KEY_W, TACT_ROLE_KEY_W, 0x1Au, 0 },
    { KEY_X, TACT_ROLE_KEY_X, 0x1Bu, 0 },
    { KEY_Y, TACT_ROLE_KEY_Y, 0x1Cu, 0 },
    { KEY_Z, TACT_ROLE_KEY_Z, 0x1Du, 0 },
    { KEY_1, TACT_ROLE_KEY_1, 0x1Eu, 0 },
    { KEY_2, TACT_ROLE_KEY_2, 0x1Fu, 0 },
    { KEY_3, TACT_ROLE_KEY_3, 0x20u, 0 },
    { KEY_4, TACT_ROLE_KEY_4, 0x21u, 0 },
    { KEY_5, TACT_ROLE_KEY_5, 0x22u, 0 },
    { KEY_6, TACT_ROLE_KEY_6, 0x23u, 0 },
    { KEY_7, TACT_ROLE_KEY_7, 0x24u, 0 },
    { KEY_8, TACT_ROLE_KEY_8, 0x25u, 0 },
    { KEY_9, TACT_ROLE_KEY_9, 0x26u, 0 },
    { KEY_0, TACT_ROLE_KEY_0, 0x27u, 0 },
    { KEY_F1, TACT_ROLE_KEY_F1, 0x3Au, 0 },
    { KEY_F2, TACT_ROLE_KEY_F2, 0x3Bu, 0 },
    { KEY_F3, TACT_ROLE_KEY_F3, 0x3Cu, 0 },
    { KEY_F4, TACT_ROLE_KEY_F4, 0x3Du, 0 },
    { KEY_F5, TACT_ROLE_KEY_F5, 0x3Eu, 0 },
    { KEY_F6, TACT_ROLE_KEY_F6, 0x3Fu, 0 },
    { KEY_F7, TACT_ROLE_KEY_F7, 0x40u, 0 },
    { KEY_F8, TACT_ROLE_KEY_F8, 0x41u, 0 },
    { KEY_F9, TACT_ROLE_KEY_F9, 0x42u, 0 },
    { KEY_F10, TACT_ROLE_KEY_F10, 0x43u, 0 },
    { KEY_F11, TACT_ROLE_KEY_F11, 0x44u, 0 },
    { KEY_F12, TACT_ROLE_KEY_F12, 0x45u, 0 },
    { KEY_ENTER, TACT_ROLE_KEY_ENTER, 0x28u, 0 },
    { KEY_ESC, TACT_ROLE_KEY_ESCAPE, 0x29u, 0 },
    { KEY_BACKSPACE, TACT_ROLE_KEY_BACKSPACE, 0x2Au, 0 },
    { KEY_TAB, TACT_ROLE_KEY_TAB, 0x2Bu, 0 },
    { KEY_SPACE, TACT_ROLE_KEY_SPACE, 0x2Cu, 0 },
    { KEY_MINUS, TACT_ROLE_KEY_MINUS, 0x2Du, 0 },
    { KEY_EQUAL, TACT_ROLE_KEY_EQUAL, 0x2Eu, 0 },
    { KEY_LEFTBRACE, TACT_ROLE_KEY_LEFT_BRACKET, 0x2Fu, 0 },
    { KEY_RIGHTBRACE, TACT_ROLE_KEY_RIGHT_BRACKET, 0x30u, 0 },
    { KEY_BACKSLASH, TACT_ROLE_KEY_BACKSLASH, 0x31u, 0 },
    { KEY_SEMICOLON, TACT_ROLE_KEY_SEMICOLON, 0x33u, 0 },
    { KEY_APOSTROPHE, TACT_ROLE_KEY_APOSTROPHE, 0x34u, 0 },
    { KEY_GRAVE, TACT_ROLE_KEY_GRAVE, 0x35u, 0 },
    { KEY_COMMA, TACT_ROLE_KEY_COMMA, 0x36u, 0 },
    { KEY_DOT, TACT_ROLE_KEY_PERIOD, 0x37u, 0 },
    { KEY_SLASH, TACT_ROLE_KEY_SLASH, 0x38u, 0 },
    { KEY_CAPSLOCK, TACT_ROLE_KEY_CAPS_LOCK, 0x39u, 0 },
    { KEY_SYSRQ, TACT_ROLE_KEY_PRINT_SCREEN, 0x46u, 0 },
    { KEY_SCROLLLOCK, TACT_ROLE_KEY_SCROLL_LOCK, 0x47u, 0 },
    { KEY_PAUSE, TACT_ROLE_KEY_PAUSE, 0x48u, 0 },
    { KEY_INSERT, TACT_ROLE_KEY_INSERT, 0x49u, 0 },
    { KEY_HOME, TACT_ROLE_KEY_HOME, 0x4Au, 0 },
    { KEY_PAGEUP, TACT_ROLE_KEY_PAGE_UP, 0x4Bu, 0 },
    { KEY_DELETE, TACT_ROLE_KEY_DELETE, 0x4Cu, 0 },
    { KEY_END, TACT_ROLE_KEY_END, 0x4Du, 0 },
    { KEY_PAGEDOWN, TACT_ROLE_KEY_PAGE_DOWN, 0x4Eu, 0 },
    { KEY_RIGHT, TACT_ROLE_KEY_RIGHT, 0x4Fu, 0 },
    { KEY_LEFT, TACT_ROLE_KEY_LEFT, 0x50u, 0 },
    { KEY_DOWN, TACT_ROLE_KEY_DOWN, 0x51u, 0 },
    { KEY_UP, TACT_ROLE_KEY_UP, 0x52u, 0 },
    { KEY_NUMLOCK, TACT_ROLE_KEY_NUM_LOCK, 0x53u, 0 },
    { KEY_KPSLASH, TACT_ROLE_KEY_KP_DIVIDE, 0x54u, 0 },
    { KEY_KPASTERISK, TACT_ROLE_KEY_KP_MULTIPLY, 0x55u, 0 },
    { KEY_KPMINUS, TACT_ROLE_KEY_KP_SUBTRACT, 0x56u, 0 },
    { KEY_KPPLUS, TACT_ROLE_KEY_KP_ADD, 0x57u, 0 },
    { KEY_KPENTER, TACT_ROLE_KEY_KP_ENTER, 0x58u, 0 },
    { KEY_KP1, TACT_ROLE_KEY_KP_1, 0x59u, 0 },
    { KEY_KP2, TACT_ROLE_KEY_KP_2, 0x5Au, 0 },
    { KEY_KP3, TACT_ROLE_KEY_KP_3, 0x5Bu, 0 },
    { KEY_KP4, TACT_ROLE_KEY_KP_4, 0x5Cu, 0 },
    { KEY_KP5, TACT_ROLE_KEY_KP_5, 0x5Du, 0 },
    { KEY_KP6, TACT_ROLE_KEY_KP_6, 0x5Eu, 0 },
    { KEY_KP7, TACT_ROLE_KEY_KP_7, 0x5Fu, 0 },
    { KEY_KP8, TACT_ROLE_KEY_KP_8, 0x60u, 0 },
    { KEY_KP9, TACT_ROLE_KEY_KP_9, 0x61u, 0 },
    { KEY_KP0, TACT_ROLE_KEY_KP_0, 0x62u, 0 },
    { KEY_KPDOT, TACT_ROLE_KEY_KP_DECIMAL, 0x63u, 0 },
    { KEY_KPCOMMA, TACT_ROLE_KEY_KP_DECIMAL, 0x85u, 0 },
    { KEY_102ND, TACT_ROLE_NONE, 0x64u, 0 },
    { KEY_COMPOSE, TACT_ROLE_KEY_MENU, 0x65u, 0 },
    { KEY_MENU, TACT_ROLE_KEY_MENU, 0x65u, 0 },
    { KEY_KPEQUAL, TACT_ROLE_NONE, 0x67u, 0 },
    { KEY_LEFTCTRL, TACT_ROLE_KEY_LEFT_CONTROL, 0xE0u, 0 },
    { KEY_LEFTSHIFT, TACT_ROLE_KEY_LEFT_SHIFT, 0xE1u, 0 },
    { KEY_LEFTALT, TACT_ROLE_KEY_LEFT_ALT, 0xE2u, 0 },
    { KEY_LEFTMETA, TACT_ROLE_KEY_LEFT_SUPER, 0xE3u, 0 },
    { KEY_RIGHTCTRL, TACT_ROLE_KEY_RIGHT_CONTROL, 0xE4u, 0 },
    { KEY_RIGHTSHIFT, TACT_ROLE_KEY_RIGHT_SHIFT, 0xE5u, 0 },
    { KEY_RIGHTALT, TACT_ROLE_KEY_RIGHT_ALT, 0xE6u, 0 },
    { KEY_RIGHTMETA, TACT_ROLE_KEY_RIGHT_SUPER, 0xE7u, 0 },
    { KEY_PLAYPAUSE, TACT_ROLE_MEDIA_PLAY_PAUSE, 0xCDu, 1 },
    { KEY_PLAYCD, TACT_ROLE_MEDIA_PLAY_PAUSE, 0xCDu, 1 },
    { KEY_PLAY, TACT_ROLE_MEDIA_PLAY_PAUSE, 0xCDu, 1 },
    { KEY_STOPCD, TACT_ROLE_MEDIA_STOP, 0xB7u, 1 },
    { KEY_STOP, TACT_ROLE_MEDIA_STOP, 0xB7u, 1 },
    { KEY_NEXTSONG, TACT_ROLE_MEDIA_NEXT, 0xB5u, 1 },
    { KEY_PREVIOUSSONG, TACT_ROLE_MEDIA_PREVIOUS, 0xB6u, 1 },
    { KEY_VOLUMEUP, TACT_ROLE_MEDIA_VOLUME_UP, 0xE9u, 1 },
    { KEY_VOLUMEDOWN, TACT_ROLE_MEDIA_VOLUME_DOWN, 0xEAu, 1 },
    { KEY_MUTE, TACT_ROLE_MEDIA_MUTE, 0xE2u, 1 },
};

static inline tact_control_role tactus_linux_keycode_to_role(unsigned code) {
    for (size_t i = 0; i < sizeof(tactus_linux_keys) / sizeof(tactus_linux_keys[0]); ++i) {
        if (tactus_linux_keys[i].code == code) return tactus_linux_keys[i].role;
    }
    return TACT_ROLE_NONE;
}

static inline tact_control_role tactus_linux_gamepad_button_to_role(
    unsigned code) {
    switch (code) {
        case BTN_SOUTH: return TACT_ROLE_GAMEPAD_SOUTH;
        case BTN_EAST: return TACT_ROLE_GAMEPAD_EAST;
        case BTN_WEST: return TACT_ROLE_GAMEPAD_WEST;
        case BTN_NORTH: return TACT_ROLE_GAMEPAD_NORTH;
        case BTN_DPAD_UP: return TACT_ROLE_GAMEPAD_DPAD_UP;
        case BTN_DPAD_DOWN: return TACT_ROLE_GAMEPAD_DPAD_DOWN;
        case BTN_DPAD_LEFT: return TACT_ROLE_GAMEPAD_DPAD_LEFT;
        case BTN_DPAD_RIGHT: return TACT_ROLE_GAMEPAD_DPAD_RIGHT;
        case BTN_TL: return TACT_ROLE_GAMEPAD_LEFT_SHOULDER;
        case BTN_TR: return TACT_ROLE_GAMEPAD_RIGHT_SHOULDER;
        case BTN_TL2: return TACT_ROLE_GAMEPAD_LEFT_TRIGGER;
        case BTN_TR2: return TACT_ROLE_GAMEPAD_RIGHT_TRIGGER;
        case BTN_THUMBL: return TACT_ROLE_GAMEPAD_LEFT_STICK_BUTTON;
        case BTN_THUMBR: return TACT_ROLE_GAMEPAD_RIGHT_STICK_BUTTON;
        case BTN_START: return TACT_ROLE_GAMEPAD_START;
        case BTN_SELECT: return TACT_ROLE_GAMEPAD_SELECT;
        case BTN_MODE: return TACT_ROLE_GAMEPAD_HOME;
        default: return TACT_ROLE_NONE;
    }
}

/* Physical Linux key code to USB HID keyboard usage (page 0x07), or 0 when
 * no standard HID keyboard usage corresponds to the code. */
static inline uint32_t tactus_linux_keycode_to_hid_usage(unsigned code) {
    for (size_t i = 0; i < sizeof(tactus_linux_keys) / sizeof(tactus_linux_keys[0]); ++i) {
        if (!tactus_linux_keys[i].media && tactus_linux_keys[i].code == code) {
            return tactus_linux_keys[i].hid_usage;
        }
    }
    return 0;
}

/* Physical Linux media key code to USB HID consumer-page usage (0x0c), or 0
 * when no standard usage corresponds. */
static inline uint32_t tactus_linux_media_keycode_to_hid_usage(unsigned code) {
    for (size_t i = 0; i < sizeof(tactus_linux_keys) / sizeof(tactus_linux_keys[0]); ++i) {
        if (tactus_linux_keys[i].media && tactus_linux_keys[i].code == code) {
            return tactus_linux_keys[i].hid_usage;
        }
    }
    return 0;
}

#endif /* TACTUS_LINUX_MAP_H */
