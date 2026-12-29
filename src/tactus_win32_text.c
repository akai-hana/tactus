/* SPDX-License-Identifier: MPL-2.0 */
/* Windows keyboard layout text translation and submission. */
#include "tactus_win32_internal.h"


void win32_submit_text_scalar(
    const tact_host *host, win32_state *st, WCHAR unit, uint64_t timestamp) {
    if (!host || !st->keyboard_token) return;
    const uint32_t value = (uint32_t)unit;
    if (value >= 0xD800u && value <= 0xDBFFu) {
        st->pending_high_surrogate = value;
        return;
    }
    uint32_t codepoint = value;
    if (value >= 0xDC00u && value <= 0xDFFFu) {
        if (st->pending_high_surrogate != 0) {
            codepoint = 0x10000u +
                ((st->pending_high_surrogate - 0xD800u) << 10) +
                (value - 0xDC00u);
            st->pending_high_surrogate = 0;
        } else {
            return;
        }
    } else if (st->pending_high_surrogate != 0) {
        st->pending_high_surrogate = 0;
    }
    (void)tactus_backend_submit_text(
        host, st->keyboard_token, timestamp, 0, codepoint);
}

void win32_update_key_state(
    win32_state *st, const RAWKEYBOARD *keyboard, int down) {
    BYTE *state = st->key_state;
    const int extended = (keyboard->Flags & RI_KEY_E0) != 0;
    const int down_bit = down ? 0x80 : 0;
    switch (keyboard->VKey) {
        case VK_SHIFT: {
            const UINT scan = MapVirtualKeyW(VK_SHIFT, MAPVK_VK_TO_VSC);
            const int right = keyboard->MakeCode == 0x36u ||
                (keyboard->MakeCode == 0 && scan == 0x36u);
            state[VK_SHIFT] = (BYTE)(down ? 0x80 : 0);
            if (right) state[VK_RSHIFT] = (BYTE)down_bit;
            else state[VK_LSHIFT] = (BYTE)down_bit;
            break;
        }
        case VK_CONTROL:
            state[VK_CONTROL] = (BYTE)down_bit;
            if (extended) state[VK_RCONTROL] = (BYTE)down_bit;
            else state[VK_LCONTROL] = (BYTE)down_bit;
            break;
        case VK_MENU:
            state[VK_MENU] = (BYTE)down_bit;
            if (extended) state[VK_RMENU] = (BYTE)down_bit;
            else state[VK_LMENU] = (BYTE)down_bit;
            break;
        case VK_LSHIFT: state[VK_SHIFT] = state[VK_LSHIFT] = (BYTE)down_bit; break;
        case VK_RSHIFT: state[VK_SHIFT] = state[VK_RSHIFT] = (BYTE)down_bit; break;
        case VK_LCONTROL: state[VK_CONTROL] = state[VK_LCONTROL] = (BYTE)down_bit; break;
        case VK_RCONTROL: state[VK_CONTROL] = state[VK_RCONTROL] = (BYTE)down_bit; break;
        case VK_LMENU: state[VK_MENU] = state[VK_LMENU] = (BYTE)down_bit; break;
        case VK_RMENU: state[VK_MENU] = state[VK_RMENU] = (BYTE)down_bit; break;
        case VK_CAPITAL:
            if (down) state[VK_CAPITAL] ^= 0x01;
            break;
        case VK_NUMLOCK:
            if (down) state[VK_NUMLOCK] ^= 0x01;
            break;
        case VK_SCROLL:
            if (down) state[VK_SCROLL] ^= 0x01;
            break;
        default:
            if (keyboard->VKey < 256u) {
                state[keyboard->VKey] = (BYTE)down_bit;
            }
            break;
    }
}
