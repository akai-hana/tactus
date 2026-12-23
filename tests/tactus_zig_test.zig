// SPDX-License-Identifier: MPL-2.0
const std = @import("std");
const tactus = @import("tactus");

test "NONE mode handle reports unavailable and supports API calls" {
    const handle = tactus.create(tactus.backend_none) orelse return error.UnexpectedNull;
    defer tactus.destroy(handle);

    const caps = tactus.capabilities(handle);
    try std.testing.expectEqual(tactus.backend_none, caps.backend);
    try std.testing.expectEqual(@as(u32, 0), caps.flags);
    try std.testing.expect(caps.backend_name != null);
    try std.testing.expect(caps.unavailable_reason != null);

    var events: [4]tactus.Event = undefined;
    try std.testing.expectEqual(@as(usize, 0), tactus.drain(handle, &events));
    try std.testing.expect(tactus.setCapture(handle, true, true));
    try std.testing.expectEqual(@as(u64, 0), tactus.droppedCount(handle));
    try std.testing.expect(tactus.nowNs() > 0);
}

test "fake backend creates and destroys through the binding" {
    const handle = tactus.create(tactus.backend_fake) orelse return error.UnexpectedNull;
    defer tactus.destroy(handle);

    const caps = tactus.capabilities(handle);
    try std.testing.expectEqual(tactus.backend_fake, caps.backend);
    try std.testing.expectEqual(
        @as(u32, tactus.cap_mouse | tactus.cap_keyboard | tactus.cap_wheel | tactus.cap_raw_motion),
        caps.flags,
    );
    try std.testing.expect(caps.unavailable_reason == null);
    try std.testing.expect(tactus.setCapture(handle, true, true));

    var events: [8]tactus.Event = undefined;
    try std.testing.expectEqual(@as(usize, 0), tactus.drain(handle, &events));
}

test "AUTO returns a handle whether or not a backend initializes" {
    const handle = tactus.create(tactus.backend_auto) orelse return error.UnexpectedNull;
    defer tactus.destroy(handle);

    const caps = tactus.capabilities(handle);
    try std.testing.expect(caps.backend_name != null);
    if (caps.backend == tactus.backend_none) {
        try std.testing.expect(caps.unavailable_reason != null);
    } else {
        try std.testing.expect(caps.unavailable_reason == null);
        try std.testing.expect(caps.flags != 0);
    }
}

test "key helpers, names, and version constants are exposed" {
    try std.testing.expectEqual(@as(u32, 0), tactus.version_major);
    try std.testing.expectEqual(@as(u32, 1), tactus.version_minor);
    try std.testing.expectEqual(@as(u32, 0), tactus.version_patch);
    try std.testing.expectEqualStrings("0.1.0", tactus.version_string);

    try std.testing.expectEqual(@as(tactus.Key, 23), tactus.key_w);
    try std.testing.expectEqual(@as(tactus.Key, 124), tactus.key_mouse_forward);
    try std.testing.expectEqualStrings("W", tactus.keyName(tactus.key_w));
    try std.testing.expectEqualStrings("KP_ENTER", tactus.keyName(tactus.key_kp_enter));
    try std.testing.expectEqualStrings("MOUSE_LEFT", tactus.keyName(tactus.key_mouse_left));
    try std.testing.expectEqualStrings("UNKNOWN", tactus.keyName(tactus.key_unknown));

    var event = tactus.Event{
        .timestamp_ns = 0,
        .type = tactus.event_key,
        .code = tactus.key_w,
        .value = 1,
        .value_y = 0,
        .flags = 0,
    };
    try std.testing.expect(tactus.eventIsDown(&event));
    try std.testing.expect(!tactus.eventIsUp(&event));
    try std.testing.expect(!tactus.eventIsSynthetic(&event));
    event.value = 0;
    event.flags = tactus.event_flag_synthetic;
    try std.testing.expect(!tactus.eventIsDown(&event));
    try std.testing.expect(tactus.eventIsUp(&event));
    try std.testing.expect(tactus.eventIsSynthetic(&event));
}
