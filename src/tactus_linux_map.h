/* SPDX-License-Identifier: MPL-2.0 */
/* Shared Linux evdev key/button to physical Tactus role mapping (internal,
 * not installed). Layout independent: Linux input codes identify physical
 * controls and never pass through keyboard layout translation. */
#ifndef TACTUS_LINUX_MAP_H
#define TACTUS_LINUX_MAP_H

#include "tactus.h"

#include <linux/input-event-codes.h>

static inline tactus_control_role tactus_linux_button_to_role(unsigned button) {
    switch (button) {
        case BTN_LEFT: return TACTUS_ROLE_POINTER_BUTTON_LEFT;
        case BTN_RIGHT: return TACTUS_ROLE_POINTER_BUTTON_RIGHT;
        case BTN_MIDDLE: return TACTUS_ROLE_POINTER_BUTTON_MIDDLE;
        case BTN_SIDE:
        case BTN_BACK: return TACTUS_ROLE_POINTER_BUTTON_BACK;
        case BTN_EXTRA:
        case BTN_FORWARD: return TACTUS_ROLE_POINTER_BUTTON_FORWARD;
        default: return TACTUS_ROLE_NONE;
    }
}

static inline tactus_control_role tactus_linux_keycode_to_role(unsigned code) {
    switch (code) {
        case KEY_A: return TACTUS_ROLE_KEY_A;
        case KEY_B: return TACTUS_ROLE_KEY_B;
        case KEY_C: return TACTUS_ROLE_KEY_C;
        case KEY_D: return TACTUS_ROLE_KEY_D;
        case KEY_E: return TACTUS_ROLE_KEY_E;
        case KEY_F: return TACTUS_ROLE_KEY_F;
        case KEY_G: return TACTUS_ROLE_KEY_G;
        case KEY_H: return TACTUS_ROLE_KEY_H;
        case KEY_I: return TACTUS_ROLE_KEY_I;
        case KEY_J: return TACTUS_ROLE_KEY_J;
        case KEY_K: return TACTUS_ROLE_KEY_K;
        case KEY_L: return TACTUS_ROLE_KEY_L;
        case KEY_M: return TACTUS_ROLE_KEY_M;
        case KEY_N: return TACTUS_ROLE_KEY_N;
        case KEY_O: return TACTUS_ROLE_KEY_O;
        case KEY_P: return TACTUS_ROLE_KEY_P;
        case KEY_Q: return TACTUS_ROLE_KEY_Q;
        case KEY_R: return TACTUS_ROLE_KEY_R;
        case KEY_S: return TACTUS_ROLE_KEY_S;
        case KEY_T: return TACTUS_ROLE_KEY_T;
        case KEY_U: return TACTUS_ROLE_KEY_U;
        case KEY_V: return TACTUS_ROLE_KEY_V;
        case KEY_W: return TACTUS_ROLE_KEY_W;
        case KEY_X: return TACTUS_ROLE_KEY_X;
        case KEY_Y: return TACTUS_ROLE_KEY_Y;
        case KEY_Z: return TACTUS_ROLE_KEY_Z;

        case KEY_0: return TACTUS_ROLE_KEY_0;
        case KEY_1: return TACTUS_ROLE_KEY_1;
        case KEY_2: return TACTUS_ROLE_KEY_2;
        case KEY_3: return TACTUS_ROLE_KEY_3;
        case KEY_4: return TACTUS_ROLE_KEY_4;
        case KEY_5: return TACTUS_ROLE_KEY_5;
        case KEY_6: return TACTUS_ROLE_KEY_6;
        case KEY_7: return TACTUS_ROLE_KEY_7;
        case KEY_8: return TACTUS_ROLE_KEY_8;
        case KEY_9: return TACTUS_ROLE_KEY_9;

        case KEY_F1: return TACTUS_ROLE_KEY_F1;
        case KEY_F2: return TACTUS_ROLE_KEY_F2;
        case KEY_F3: return TACTUS_ROLE_KEY_F3;
        case KEY_F4: return TACTUS_ROLE_KEY_F4;
        case KEY_F5: return TACTUS_ROLE_KEY_F5;
        case KEY_F6: return TACTUS_ROLE_KEY_F6;
        case KEY_F7: return TACTUS_ROLE_KEY_F7;
        case KEY_F8: return TACTUS_ROLE_KEY_F8;
        case KEY_F9: return TACTUS_ROLE_KEY_F9;
        case KEY_F10: return TACTUS_ROLE_KEY_F10;
        case KEY_F11: return TACTUS_ROLE_KEY_F11;
        case KEY_F12: return TACTUS_ROLE_KEY_F12;

        case KEY_ESC: return TACTUS_ROLE_KEY_ESCAPE;
        case KEY_TAB: return TACTUS_ROLE_KEY_TAB;
        case KEY_CAPSLOCK: return TACTUS_ROLE_KEY_CAPS_LOCK;
        case KEY_BACKSPACE: return TACTUS_ROLE_KEY_BACKSPACE;
        case KEY_ENTER: return TACTUS_ROLE_KEY_ENTER;
        case KEY_SPACE: return TACTUS_ROLE_KEY_SPACE;

        case KEY_LEFTSHIFT: return TACTUS_ROLE_KEY_LEFT_SHIFT;
        case KEY_RIGHTSHIFT: return TACTUS_ROLE_KEY_RIGHT_SHIFT;
        case KEY_LEFTCTRL: return TACTUS_ROLE_KEY_LEFT_CONTROL;
        case KEY_RIGHTCTRL: return TACTUS_ROLE_KEY_RIGHT_CONTROL;
        case KEY_LEFTALT: return TACTUS_ROLE_KEY_LEFT_ALT;
        case KEY_RIGHTALT: return TACTUS_ROLE_KEY_RIGHT_ALT;
        case KEY_LEFTMETA: return TACTUS_ROLE_KEY_LEFT_SUPER;
        case KEY_RIGHTMETA: return TACTUS_ROLE_KEY_RIGHT_SUPER;

        case KEY_MINUS: return TACTUS_ROLE_KEY_MINUS;
        case KEY_EQUAL: return TACTUS_ROLE_KEY_EQUAL;
        case KEY_LEFTBRACE: return TACTUS_ROLE_KEY_LEFT_BRACKET;
        case KEY_RIGHTBRACE: return TACTUS_ROLE_KEY_RIGHT_BRACKET;
        case KEY_BACKSLASH: return TACTUS_ROLE_KEY_BACKSLASH;
        case KEY_SEMICOLON: return TACTUS_ROLE_KEY_SEMICOLON;
        case KEY_APOSTROPHE: return TACTUS_ROLE_KEY_APOSTROPHE;
        case KEY_GRAVE: return TACTUS_ROLE_KEY_GRAVE;
        case KEY_COMMA: return TACTUS_ROLE_KEY_COMMA;
        case KEY_DOT: return TACTUS_ROLE_KEY_PERIOD;
        case KEY_SLASH: return TACTUS_ROLE_KEY_SLASH;

        case KEY_INSERT: return TACTUS_ROLE_KEY_INSERT;
        case KEY_DELETE: return TACTUS_ROLE_KEY_DELETE;
        case KEY_HOME: return TACTUS_ROLE_KEY_HOME;
        case KEY_END: return TACTUS_ROLE_KEY_END;
        case KEY_PAGEUP: return TACTUS_ROLE_KEY_PAGE_UP;
        case KEY_PAGEDOWN: return TACTUS_ROLE_KEY_PAGE_DOWN;
        case KEY_UP: return TACTUS_ROLE_KEY_UP;
        case KEY_DOWN: return TACTUS_ROLE_KEY_DOWN;
        case KEY_LEFT: return TACTUS_ROLE_KEY_LEFT;
        case KEY_RIGHT: return TACTUS_ROLE_KEY_RIGHT;

        case KEY_KP0: return TACTUS_ROLE_KEY_KP_0;
        case KEY_KP1: return TACTUS_ROLE_KEY_KP_1;
        case KEY_KP2: return TACTUS_ROLE_KEY_KP_2;
        case KEY_KP3: return TACTUS_ROLE_KEY_KP_3;
        case KEY_KP4: return TACTUS_ROLE_KEY_KP_4;
        case KEY_KP5: return TACTUS_ROLE_KEY_KP_5;
        case KEY_KP6: return TACTUS_ROLE_KEY_KP_6;
        case KEY_KP7: return TACTUS_ROLE_KEY_KP_7;
        case KEY_KP8: return TACTUS_ROLE_KEY_KP_8;
        case KEY_KP9: return TACTUS_ROLE_KEY_KP_9;
        case KEY_KPDOT:
        case KEY_KPCOMMA: return TACTUS_ROLE_KEY_KP_DECIMAL;
        case KEY_KPSLASH: return TACTUS_ROLE_KEY_KP_DIVIDE;
        case KEY_KPASTERISK: return TACTUS_ROLE_KEY_KP_MULTIPLY;
        case KEY_KPMINUS: return TACTUS_ROLE_KEY_KP_SUBTRACT;
        case KEY_KPPLUS: return TACTUS_ROLE_KEY_KP_ADD;
        case KEY_KPENTER: return TACTUS_ROLE_KEY_KP_ENTER;
        case KEY_NUMLOCK: return TACTUS_ROLE_KEY_NUM_LOCK;

        case KEY_SYSRQ: return TACTUS_ROLE_KEY_PRINT_SCREEN;
        case KEY_SCROLLLOCK: return TACTUS_ROLE_KEY_SCROLL_LOCK;
        case KEY_PAUSE: return TACTUS_ROLE_KEY_PAUSE;
        case KEY_COMPOSE:
        case KEY_MENU: return TACTUS_ROLE_KEY_MENU;

        /* Media / consumer keys (non-layout physical identity). */
        case KEY_PLAYPAUSE:
        case KEY_PLAYCD:
        case KEY_PLAY: return TACTUS_ROLE_MEDIA_PLAY_PAUSE;
        case KEY_STOPCD:
        case KEY_STOP: return TACTUS_ROLE_MEDIA_STOP;
        case KEY_NEXTSONG: return TACTUS_ROLE_MEDIA_NEXT;
        case KEY_PREVIOUSSONG: return TACTUS_ROLE_MEDIA_PREVIOUS;
        case KEY_VOLUMEUP: return TACTUS_ROLE_MEDIA_VOLUME_UP;
        case KEY_VOLUMEDOWN: return TACTUS_ROLE_MEDIA_VOLUME_DOWN;
        case KEY_MUTE: return TACTUS_ROLE_MEDIA_MUTE;
        default: return TACTUS_ROLE_NONE;
    }
}

static inline tactus_control_role tactus_linux_gamepad_button_to_role(
    unsigned code) {
    switch (code) {
        case BTN_SOUTH: return TACTUS_ROLE_GAMEPAD_SOUTH;
        case BTN_EAST: return TACTUS_ROLE_GAMEPAD_EAST;
        case BTN_WEST: return TACTUS_ROLE_GAMEPAD_WEST;
        case BTN_NORTH: return TACTUS_ROLE_GAMEPAD_NORTH;
        case BTN_DPAD_UP: return TACTUS_ROLE_GAMEPAD_DPAD_UP;
        case BTN_DPAD_DOWN: return TACTUS_ROLE_GAMEPAD_DPAD_DOWN;
        case BTN_DPAD_LEFT: return TACTUS_ROLE_GAMEPAD_DPAD_LEFT;
        case BTN_DPAD_RIGHT: return TACTUS_ROLE_GAMEPAD_DPAD_RIGHT;
        case BTN_TL: return TACTUS_ROLE_GAMEPAD_LEFT_SHOULDER;
        case BTN_TR: return TACTUS_ROLE_GAMEPAD_RIGHT_SHOULDER;
        case BTN_TL2: return TACTUS_ROLE_GAMEPAD_LEFT_TRIGGER;
        case BTN_TR2: return TACTUS_ROLE_GAMEPAD_RIGHT_TRIGGER;
        case BTN_THUMBL: return TACTUS_ROLE_GAMEPAD_LEFT_STICK_BUTTON;
        case BTN_THUMBR: return TACTUS_ROLE_GAMEPAD_RIGHT_STICK_BUTTON;
        case BTN_START: return TACTUS_ROLE_GAMEPAD_START;
        case BTN_SELECT: return TACTUS_ROLE_GAMEPAD_SELECT;
        case BTN_MODE: return TACTUS_ROLE_GAMEPAD_HOME;
        default: return TACTUS_ROLE_NONE;
    }
}

/* Physical Linux key code to USB HID keyboard usage (page 0x07), or 0 when
 * no standard HID keyboard usage corresponds to the code. */
static inline uint32_t tactus_linux_keycode_to_hid_usage(unsigned code) {
    switch (code) {
        case KEY_A: return 0x04u;
        case KEY_B: return 0x05u;
        case KEY_C: return 0x06u;
        case KEY_D: return 0x07u;
        case KEY_E: return 0x08u;
        case KEY_F: return 0x09u;
        case KEY_G: return 0x0Au;
        case KEY_H: return 0x0Bu;
        case KEY_I: return 0x0Cu;
        case KEY_J: return 0x0Du;
        case KEY_K: return 0x0Eu;
        case KEY_L: return 0x0Fu;
        case KEY_M: return 0x10u;
        case KEY_N: return 0x11u;
        case KEY_O: return 0x12u;
        case KEY_P: return 0x13u;
        case KEY_Q: return 0x14u;
        case KEY_R: return 0x15u;
        case KEY_S: return 0x16u;
        case KEY_T: return 0x17u;
        case KEY_U: return 0x18u;
        case KEY_V: return 0x19u;
        case KEY_W: return 0x1Au;
        case KEY_X: return 0x1Bu;
        case KEY_Y: return 0x1Cu;
        case KEY_Z: return 0x1Du;

        case KEY_1: return 0x1Eu;
        case KEY_2: return 0x1Fu;
        case KEY_3: return 0x20u;
        case KEY_4: return 0x21u;
        case KEY_5: return 0x22u;
        case KEY_6: return 0x23u;
        case KEY_7: return 0x24u;
        case KEY_8: return 0x25u;
        case KEY_9: return 0x26u;
        case KEY_0: return 0x27u;

        case KEY_F1: return 0x3Au;
        case KEY_F2: return 0x3Bu;
        case KEY_F3: return 0x3Cu;
        case KEY_F4: return 0x3Du;
        case KEY_F5: return 0x3Eu;
        case KEY_F6: return 0x3Fu;
        case KEY_F7: return 0x40u;
        case KEY_F8: return 0x41u;
        case KEY_F9: return 0x42u;
        case KEY_F10: return 0x43u;
        case KEY_F11: return 0x44u;
        case KEY_F12: return 0x45u;

        case KEY_ENTER: return 0x28u;
        case KEY_ESC: return 0x29u;
        case KEY_BACKSPACE: return 0x2Au;
        case KEY_TAB: return 0x2Bu;
        case KEY_SPACE: return 0x2Cu;
        case KEY_MINUS: return 0x2Du;
        case KEY_EQUAL: return 0x2Eu;
        case KEY_LEFTBRACE: return 0x2Fu;
        case KEY_RIGHTBRACE: return 0x30u;
        case KEY_BACKSLASH: return 0x31u;
        case KEY_SEMICOLON: return 0x33u;
        case KEY_APOSTROPHE: return 0x34u;
        case KEY_GRAVE: return 0x35u;
        case KEY_COMMA: return 0x36u;
        case KEY_DOT: return 0x37u;
        case KEY_SLASH: return 0x38u;
        case KEY_CAPSLOCK: return 0x39u;
        case KEY_SYSRQ: return 0x46u;
        case KEY_SCROLLLOCK: return 0x47u;
        case KEY_PAUSE: return 0x48u;
        case KEY_INSERT: return 0x49u;
        case KEY_HOME: return 0x4Au;
        case KEY_PAGEUP: return 0x4Bu;
        case KEY_DELETE: return 0x4Cu;
        case KEY_END: return 0x4Du;
        case KEY_PAGEDOWN: return 0x4Eu;
        case KEY_RIGHT: return 0x4Fu;
        case KEY_LEFT: return 0x50u;
        case KEY_DOWN: return 0x51u;
        case KEY_UP: return 0x52u;
        case KEY_NUMLOCK: return 0x53u;
        case KEY_KPSLASH: return 0x54u;
        case KEY_KPASTERISK: return 0x55u;
        case KEY_KPMINUS: return 0x56u;
        case KEY_KPPLUS: return 0x57u;
        case KEY_KPENTER: return 0x58u;
        case KEY_KP1: return 0x59u;
        case KEY_KP2: return 0x5Au;
        case KEY_KP3: return 0x5Bu;
        case KEY_KP4: return 0x5Cu;
        case KEY_KP5: return 0x5Du;
        case KEY_KP6: return 0x5Eu;
        case KEY_KP7: return 0x5Fu;
        case KEY_KP8: return 0x60u;
        case KEY_KP9: return 0x61u;
        case KEY_KP0: return 0x62u;
        case KEY_KPDOT: return 0x63u;
        case KEY_KPCOMMA: return 0x85u;
        case KEY_102ND: return 0x64u;
        case KEY_COMPOSE:
        case KEY_MENU: return 0x65u;
        case KEY_KPEQUAL: return 0x67u;
        case KEY_LEFTCTRL: return 0xE0u;
        case KEY_LEFTSHIFT: return 0xE1u;
        case KEY_LEFTALT: return 0xE2u;
        case KEY_LEFTMETA: return 0xE3u;
        case KEY_RIGHTCTRL: return 0xE4u;
        case KEY_RIGHTSHIFT: return 0xE5u;
        case KEY_RIGHTALT: return 0xE6u;
        case KEY_RIGHTMETA: return 0xE7u;
        default: return 0;
    }
}

/* Physical Linux media key code to USB HID consumer-page usage (0x0c), or 0
 * when no standard usage corresponds. */
static inline uint32_t tactus_linux_media_keycode_to_hid_usage(unsigned code) {
    switch (code) {
        case KEY_PLAYPAUSE:
        case KEY_PLAYCD:
        case KEY_PLAY: return 0xCDu;
        case KEY_STOPCD:
        case KEY_STOP: return 0xB7u;
        case KEY_NEXTSONG: return 0xB5u;
        case KEY_PREVIOUSSONG: return 0xB6u;
        case KEY_VOLUMEUP: return 0xE9u;
        case KEY_VOLUMEDOWN: return 0xEAu;
        case KEY_MUTE: return 0xE2u;
        default: return 0;
    }
}

#endif /* TACTUS_LINUX_MAP_H */
