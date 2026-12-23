/* SPDX-License-Identifier: MPL-2.0 */
/* Shared Linux evdev key/button mapping helpers (internal, not installed). */
#ifndef TACTUS_LINUX_MAP_H
#define TACTUS_LINUX_MAP_H

#include "tactus.h"

#include <linux/input-event-codes.h>

static unsigned tactus_linux_button_to_key(unsigned button) {
    switch (button) {
        case BTN_LEFT: return TACTUS_KEY_MOUSE_LEFT;
        case BTN_RIGHT: return TACTUS_KEY_MOUSE_RIGHT;
        case BTN_MIDDLE: return TACTUS_KEY_MOUSE_MIDDLE;
        case BTN_SIDE:
        case BTN_BACK: return TACTUS_KEY_MOUSE_BACK;
        case BTN_EXTRA:
        case BTN_FORWARD: return TACTUS_KEY_MOUSE_FORWARD;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

static unsigned tactus_linux_keycode_to_key(unsigned code) {
    switch (code) {
        case KEY_A: return TACTUS_KEY_A;
        case KEY_B: return TACTUS_KEY_B;
        case KEY_C: return TACTUS_KEY_C;
        case KEY_D: return TACTUS_KEY_D;
        case KEY_E: return TACTUS_KEY_E;
        case KEY_F: return TACTUS_KEY_F;
        case KEY_G: return TACTUS_KEY_G;
        case KEY_H: return TACTUS_KEY_H;
        case KEY_I: return TACTUS_KEY_I;
        case KEY_J: return TACTUS_KEY_J;
        case KEY_K: return TACTUS_KEY_K;
        case KEY_L: return TACTUS_KEY_L;
        case KEY_M: return TACTUS_KEY_M;
        case KEY_N: return TACTUS_KEY_N;
        case KEY_O: return TACTUS_KEY_O;
        case KEY_P: return TACTUS_KEY_P;
        case KEY_Q: return TACTUS_KEY_Q;
        case KEY_R: return TACTUS_KEY_R;
        case KEY_S: return TACTUS_KEY_S;
        case KEY_T: return TACTUS_KEY_T;
        case KEY_U: return TACTUS_KEY_U;
        case KEY_V: return TACTUS_KEY_V;
        case KEY_W: return TACTUS_KEY_W;
        case KEY_X: return TACTUS_KEY_X;
        case KEY_Y: return TACTUS_KEY_Y;
        case KEY_Z: return TACTUS_KEY_Z;

        case KEY_0: return TACTUS_KEY_0;
        case KEY_1: return TACTUS_KEY_1;
        case KEY_2: return TACTUS_KEY_2;
        case KEY_3: return TACTUS_KEY_3;
        case KEY_4: return TACTUS_KEY_4;
        case KEY_5: return TACTUS_KEY_5;
        case KEY_6: return TACTUS_KEY_6;
        case KEY_7: return TACTUS_KEY_7;
        case KEY_8: return TACTUS_KEY_8;
        case KEY_9: return TACTUS_KEY_9;

        case KEY_F1: return TACTUS_KEY_F1;
        case KEY_F2: return TACTUS_KEY_F2;
        case KEY_F3: return TACTUS_KEY_F3;
        case KEY_F4: return TACTUS_KEY_F4;
        case KEY_F5: return TACTUS_KEY_F5;
        case KEY_F6: return TACTUS_KEY_F6;
        case KEY_F7: return TACTUS_KEY_F7;
        case KEY_F8: return TACTUS_KEY_F8;
        case KEY_F9: return TACTUS_KEY_F9;
        case KEY_F10: return TACTUS_KEY_F10;
        case KEY_F11: return TACTUS_KEY_F11;
        case KEY_F12: return TACTUS_KEY_F12;

        case KEY_ESC: return TACTUS_KEY_ESCAPE;
        case KEY_TAB: return TACTUS_KEY_TAB;
        case KEY_CAPSLOCK: return TACTUS_KEY_CAPS_LOCK;
        case KEY_BACKSPACE: return TACTUS_KEY_BACKSPACE;
        case KEY_ENTER: return TACTUS_KEY_ENTER;
        case KEY_SPACE: return TACTUS_KEY_SPACE;

        case KEY_LEFTSHIFT: return TACTUS_KEY_LEFT_SHIFT;
        case KEY_RIGHTSHIFT: return TACTUS_KEY_RIGHT_SHIFT;
        case KEY_LEFTCTRL: return TACTUS_KEY_LEFT_CONTROL;
        case KEY_RIGHTCTRL: return TACTUS_KEY_RIGHT_CONTROL;
        case KEY_LEFTALT: return TACTUS_KEY_LEFT_ALT;
        case KEY_RIGHTALT: return TACTUS_KEY_RIGHT_ALT;
        case KEY_LEFTMETA: return TACTUS_KEY_LEFT_SUPER;
        case KEY_RIGHTMETA: return TACTUS_KEY_RIGHT_SUPER;

        case KEY_MINUS: return TACTUS_KEY_MINUS;
        case KEY_EQUAL: return TACTUS_KEY_EQUAL;
        case KEY_LEFTBRACE: return TACTUS_KEY_LEFT_BRACKET;
        case KEY_RIGHTBRACE: return TACTUS_KEY_RIGHT_BRACKET;
        case KEY_BACKSLASH: return TACTUS_KEY_BACKSLASH;
        case KEY_SEMICOLON: return TACTUS_KEY_SEMICOLON;
        case KEY_APOSTROPHE: return TACTUS_KEY_APOSTROPHE;
        case KEY_GRAVE: return TACTUS_KEY_GRAVE;
        case KEY_COMMA: return TACTUS_KEY_COMMA;
        case KEY_DOT: return TACTUS_KEY_PERIOD;
        case KEY_SLASH: return TACTUS_KEY_SLASH;

        case KEY_INSERT: return TACTUS_KEY_INSERT;
        case KEY_DELETE: return TACTUS_KEY_DELETE;
        case KEY_HOME: return TACTUS_KEY_HOME;
        case KEY_END: return TACTUS_KEY_END;
        case KEY_PAGEUP: return TACTUS_KEY_PAGE_UP;
        case KEY_PAGEDOWN: return TACTUS_KEY_PAGE_DOWN;
        case KEY_UP: return TACTUS_KEY_UP;
        case KEY_DOWN: return TACTUS_KEY_DOWN;
        case KEY_LEFT: return TACTUS_KEY_LEFT;
        case KEY_RIGHT: return TACTUS_KEY_RIGHT;

        case KEY_KP0: return TACTUS_KEY_KP_0;
        case KEY_KP1: return TACTUS_KEY_KP_1;
        case KEY_KP2: return TACTUS_KEY_KP_2;
        case KEY_KP3: return TACTUS_KEY_KP_3;
        case KEY_KP4: return TACTUS_KEY_KP_4;
        case KEY_KP5: return TACTUS_KEY_KP_5;
        case KEY_KP6: return TACTUS_KEY_KP_6;
        case KEY_KP7: return TACTUS_KEY_KP_7;
        case KEY_KP8: return TACTUS_KEY_KP_8;
        case KEY_KP9: return TACTUS_KEY_KP_9;
        case KEY_KPDOT:
        case KEY_KPCOMMA: return TACTUS_KEY_KP_DECIMAL;
        case KEY_KPSLASH: return TACTUS_KEY_KP_DIVIDE;
        case KEY_KPASTERISK: return TACTUS_KEY_KP_MULTIPLY;
        case KEY_KPMINUS: return TACTUS_KEY_KP_SUBTRACT;
        case KEY_KPPLUS: return TACTUS_KEY_KP_ADD;
        case KEY_KPENTER: return TACTUS_KEY_KP_ENTER;
        case KEY_NUMLOCK: return TACTUS_KEY_NUM_LOCK;

        case KEY_SYSRQ: return TACTUS_KEY_PRINT_SCREEN;
        case KEY_SCROLLLOCK: return TACTUS_KEY_SCROLL_LOCK;
        case KEY_PAUSE: return TACTUS_KEY_PAUSE;
        case KEY_COMPOSE:
        case KEY_MENU: return TACTUS_KEY_MENU;
        default: return TACTUS_KEY_UNKNOWN;
    }
}

#endif /* TACTUS_LINUX_MAP_H */
