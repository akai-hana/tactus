/* SPDX-License-Identifier: MPL-2.0 */
/* macOS keyboard layout translation and Unicode text submission. */
#include "tactus_macos_internal.h"


/* USB HID keyboard usage (page 0x07) to macOS virtual key code. */
static const uint8_t macos_hid_usage_to_vk_table[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x0B, 0x08, 0x02,
    0x0E, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25,
    0x2E, 0x2D, 0x1F, 0x23, 0x0C, 0x0F, 0x01, 0x11,
    0x20, 0x09, 0x0D, 0x07, 0x10, 0x06, 0x12, 0x13,
    0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19, 0x1D,
    0x24, 0x35, 0x33, 0x30, 0x31, 0x1B, 0x18, 0x21,
    0x1E, 0x2A, 0x64, 0x29, 0x27, 0x32, 0x2B, 0x2F,
    0x2C, 0x39, 0x7A, 0x78, 0x63, 0x76, 0x60, 0x61,
    0x62, 0x64, 0x65, 0x6D, 0x67, 0x6F, 0x69, 0x6B,
    0x71, 0x72, 0x73, 0x74, 0x75, 0x77, 0x79, 0x7C,
    0x7B, 0x7D, 0x7E, 0x47, 0x4B, 0x43, 0x4E, 0x45,
    0x4C, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5B, 0x5C, 0x52, 0x41, 0x0A, 0x6E, 0xFF, 0x51,
    0x69, 0x6B, 0x71, 0x6A, 0x40, 0x4F, 0x5A, 0x62,
    0x37, 0x47, 0x4F, 0x5C, 0x4D, 0x5E, 0x5D,
};

uint8_t macos_hid_usage_to_vk(uint32_t usage) {
    if (usage >= sizeof(macos_hid_usage_to_vk_table)) return 0xFF;
    return macos_hid_usage_to_vk_table[usage];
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
