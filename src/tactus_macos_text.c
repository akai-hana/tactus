/* SPDX-License-Identifier: MPL-2.0 */
/* tactus_macos.c split: text concern. */
#include "tactus_macos_internal.h"


uint8_t macos_hid_usage_to_vk(uint32_t usage) {
    switch (usage) {
        case 0x04: return 0x00; case 0x05: return 0x0B;
        case 0x06: return 0x08; case 0x07: return 0x02;
        case 0x08: return 0x0E; case 0x09: return 0x03;
        case 0x0A: return 0x05; case 0x0B: return 0x04;
        case 0x0C: return 0x22; case 0x0D: return 0x26;
        case 0x0E: return 0x28; case 0x0F: return 0x25;
        case 0x10: return 0x2E; case 0x11: return 0x2D;
        case 0x12: return 0x1F; case 0x13: return 0x23;
        case 0x14: return 0x0C; case 0x15: return 0x0F;
        case 0x16: return 0x01; case 0x17: return 0x11;
        case 0x18: return 0x20; case 0x19: return 0x09;
        case 0x1A: return 0x0D; case 0x1B: return 0x07;
        case 0x1C: return 0x10; case 0x1D: return 0x06;
        case 0x1E: return 0x12; case 0x1F: return 0x13;
        case 0x20: return 0x14; case 0x21: return 0x15;
        case 0x22: return 0x17; case 0x23: return 0x16;
        case 0x24: return 0x1A; case 0x25: return 0x1C;
        case 0x26: return 0x19; case 0x27: return 0x1D;
        case 0x28: return 0x24; case 0x29: return 0x35;
        case 0x2A: return 0x33; case 0x2B: return 0x30;
        case 0x2C: return 0x31; case 0x2D: return 0x1B;
        case 0x2E: return 0x18; case 0x2F: return 0x21;
        case 0x30: return 0x1E; case 0x31: return 0x2A;
        case 0x32: return 0x64; case 0x33: return 0x29;
        case 0x34: return 0x27; case 0x35: return 0x32;
        case 0x36: return 0x2B; case 0x37: return 0x2F;
        case 0x38: return 0x2C; case 0x39: return 0x39;
        case 0x3A: return 0x7A; case 0x3B: return 0x78;
        case 0x3C: return 0x63; case 0x3D: return 0x76;
        case 0x3E: return 0x60; case 0x3F: return 0x61;
        case 0x40: return 0x62; case 0x41: return 0x64;
        case 0x42: return 0x65; case 0x43: return 0x6D;
        case 0x44: return 0x67; case 0x45: return 0x6F;
        case 0x46: return 0x69; case 0x47: return 0x6B;
        case 0x48: return 0x71; case 0x49: return 0x72;
        case 0x4A: return 0x73; case 0x4B: return 0x74;
        case 0x4C: return 0x75; case 0x4D: return 0x77;
        case 0x4E: return 0x79; case 0x4F: return 0x7C;
        case 0x50: return 0x7B; case 0x51: return 0x7D;
        case 0x52: return 0x7E; case 0x53: return 0x47;
        case 0x54: return 0x4B; case 0x55: return 0x43;
        case 0x56: return 0x4E; case 0x57: return 0x45;
        case 0x58: return 0x4C; case 0x59: return 0x53;
        case 0x5A: return 0x54; case 0x5B: return 0x55;
        case 0x5C: return 0x56; case 0x5D: return 0x57;
        case 0x5E: return 0x58; case 0x5F: return 0x59;
        case 0x60: return 0x5B; case 0x61: return 0x5C;
        case 0x62: return 0x52; case 0x63: return 0x41;
        case 0x64: return 0x0A; case 0x65: return 0x6E;
        case 0x67: return 0x51; case 0x68: return 0x69;
        case 0x69: return 0x6B; case 0x6A: return 0x71;
        case 0x6B: return 0x6A; case 0x6C: return 0x40;
        case 0x6D: return 0x4F; case 0x6E: return 0x5A;
        case 0x6F: return 0x62; case 0x70: return 0x37;
        case 0x71: return 0x47; case 0x72: return 0x4F;
        case 0x73: return 0x5C; case 0x74: return 0x4D;
        case 0x75: return 0x5E; case 0x76: return 0x5D;
        default: return 0xFF;
    }
}

uint32_t macos_keyboard_modifier_mask(const macos_state *st) {
    uint32_t mods = 0;
    if (st->key_down[0xE1] || st->key_down[0xE5]) mods |= shiftKey;
    if (st->key_down[0xE0] || st->key_down[0xE4]) mods |= controlKey;
    if (st->key_down[0xE2] || st->key_down[0xE6]) mods |= optionKey;
    if (st->key_down[0xE3] || st->key_down[0xE7]) mods |= cmdKey;
    if (st->caps_locked) mods |= alphaLock;
    return mods;
}

void macos_submit_text_scalar(
    macos_state *st, tactus_device_token *token, uint64_t timestamp,
    uint32_t value) {
    if (!st->host || !token) return;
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
    const tactus_submit_time time = macos_hid_time(st, timestamp);
    (void)tactus_backend_submit_text_timed(
        st->host, token, &time, 0, codepoint);
}

void macos_translate_key(
    macos_state *st, macos_hid_device *dev, uint32_t usage,
    uint64_t timestamp) {
    const uint8_t vk = macos_hid_usage_to_vk(usage);
    if (vk == 0xFF || !dev->token) return;
    TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
    if (!source) return;
    CFDataRef data = (CFDataRef)TISGetInputSourceProperty(
        source, kTISPropertyUnicodeKeyLayoutData);
    if (!data || CFGetTypeID(data) != CFDataGetTypeID()) {
        CFRelease(source);
        return;
    }
    const UCKeyboardLayout *layout =
        (const UCKeyboardLayout *)CFDataGetBytePtr(data);
    if (!layout) {
        CFRelease(source);
        return;
    }
    const uint32_t modifiers = macos_keyboard_modifier_mask(st);
    UniChar chars[8];
    UniCharCount length = 0;
    const OSStatus status = UCKeyTranslate(
        layout, (UInt16)vk, kUCKeyActionDown,
        (modifiers >> 8) & 0xFFu, (UInt32)LMGetKbdType(), 0,
        &st->dead_key_state, (UniCharCount)(sizeof(chars) / sizeof(chars[0])),
        &length, chars);
    CFRelease(source);
    if (status != noErr || length == 0) return;
    for (UniCharCount i = 0; i < length; ++i) {
        macos_submit_text_scalar(
            st, dev->token, timestamp, (uint32_t)chars[i]);
    }
}

void macos_handle_keyboard_element(
    macos_state *st, macos_hid_device *dev, uint32_t usage, int press,
    uint64_t timestamp) {
    if (st->flushing || usage == 0 || usage >= 0x100u) return;
    if (usage >= 0xE0u && usage <= 0xE7u) {
        st->key_down[usage] = press ? 1 : 0;
        return;
    }
    if (usage == 0x39u) {
        if (press && !st->key_down[usage]) {
            st->caps_locked = !st->caps_locked;
        }
        st->key_down[usage] = press ? 1 : 0;
        return;
    }
    if (!press) {
        st->key_down[usage] = 0;
        return;
    }
    st->key_down[usage] = 1;
    macos_translate_key(st, dev, usage, timestamp);
}
