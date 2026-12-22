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
