// SPDX-License-Identifier: MPL-2.0
const std = @import("std");
const tactus = @import("tactus");

// Test-only view of the optional public test seam (include/tactus_test.h).
// The test backend is always compiled into the Zig test module; declare the
// ABI here so Zig tests can drive arbitrary devices.
const TestControlDesc = extern struct {
    kind: tactus.ControlKind,
    flags: u32,
    role: tactus.ControlRole,
    usage_page: u32,
    usage: u32,
    native_type: u32,
    native_code: u32,
    min_value: i32,
    max_value: i32,
    neutral_value: i32,
    initial_value: i32,
    initial_valid: c_int,
    name: ?[*:0]const u8,
    unit: ?[*:0]const u8,
};

const TestOutputDesc = extern struct {
    kind: tactus.OutputKind,
    flags: u32,
    usage_page: u32,
    usage: u32,
    native_type: u32,
    native_code: u32,
    min_value: i32,
    max_value: i32,
    report_size: u32,
    name: ?[*:0]const u8,
};

const TestDeviceDesc = extern struct {
    class_flags: u32,
    vendor_id: u32,
    product_id: u32,
    bus: u32,
    name: ?[*:0]const u8,
    controls: ?[*]const TestControlDesc,
    control_count: u32,
    max_contacts: u32,
    outputs: ?[*]const TestOutputDesc,
    output_count: u32,
};

const TestFrameEntry = extern struct {
    control_id: u32,
    value: i32,
    flags: u32,
};

extern fn tact_test_add_device(
    input: *tactus.Handle,
    desc: *const TestDeviceDesc,
    device_id: *u32,
) c_int;
extern fn tact_test_remove_device(input: *tactus.Handle, device_id: u32) c_int;
extern fn tact_test_submit_frame(
    input: *tactus.Handle,
    device_id: u32,
    timestamp_ns: u64,
    frame: u32,
    entries: [*]const TestFrameEntry,
    count: usize,
) c_int;
extern fn tact_test_set_resync(
    input: *tactus.Handle,
    device_id: u32,
    entries: [*]const TestFrameEntry,
    count: usize,
) c_int;
extern fn tact_test_barrier(input: *tactus.Handle, timeout_ms: c_int) c_int;

fn addDevice(input: *tactus.Handle, desc: *const TestDeviceDesc) !u32 {
    var id: u32 = 0;
    if (tact_test_add_device(input, desc, &id) != 0) return error.TestAddFailed;
    return id;
}

fn barrier(input: *tactus.Handle) !void {
    if (tact_test_barrier(input, 5000) != 0) return error.TestBarrierFailed;
}

fn expectValue(actual: anytype, expected: anytype) !void {
    const Actual = @TypeOf(actual);
    if (@typeInfo(Actual) == .int and @typeInfo(@TypeOf(expected)) == .int) {
        try std.testing.expectEqual(actual, @as(Actual, @intCast(expected)));
    } else {
        try std.testing.expectEqual(actual, expected);
    }
}

fn asU32(value: anytype) u32 {
    return @intCast(value);
}

test "NONE mode handle reports unavailable and supports API calls" {
    const handle = tactus.create(tactus.backend_none) orelse return error.UnexpectedNull;
    defer tactus.close(handle);

    const caps = tactus.capabilities(handle);
    try expectValue(tactus.backend_none, caps.backend);
    try expectValue(@as(u32, 0), caps.flags);
    try std.testing.expect(caps.backend_name != null);
    try std.testing.expect(caps.unavailable_reason != null);
    try std.testing.expectEqualStrings("none", tactus.cString(caps.backend_name));
    try std.testing.expect(tactus.cString(caps.unavailable_reason).len > 0);

    var events: [4]tactus.Event = undefined;
    try expectValue(@as(usize, 0), tactus.drain(handle, &events));
    try std.testing.expect(tactus.setCapture(handle, true, true));
    try expectValue(@as(u64, 0), tactus.statistics(handle).?.dropped);
    try std.testing.expect(tactus.nowNs() > 0);

    const list = tactus.loadDevices(handle) orelse return error.UnexpectedNull;
    defer tactus.unloadDevices(list);
    try expectValue(@as(u32, 0), list.count);
    try std.testing.expect(tactus.findDevice(list, 0) == null);
}

test "test backend exposes generic capabilities and lifecycle" {
    const handle = tactus.create(tactus.backend_test) orelse return error.UnexpectedNull;
    defer tactus.close(handle);

    const caps = tactus.capabilities(handle);
    try expectValue(tactus.backend_test, caps.backend);
    try expectValue(tactus.feature_hotplug | tactus.feature_state_query |
        tactus.feature_contacts | tactus.feature_gestures | tactus.feature_text |
        tactus.feature_output | tactus.feature_frame_grouping |
        tactus.feature_gamepad | tactus.feature_active_layout_text |
        tactus.feature_output_led | tactus.feature_output_rumble |
        tactus.feature_output_report, caps.flags);
    try std.testing.expect(caps.unavailable_reason == null);
    try std.testing.expectEqualStrings("test", tactus.cString(caps.backend_name));
    try std.testing.expect(tactus.setCapture(handle, true, true));

    var events: [8]tactus.Event = undefined;
    try expectValue(@as(usize, 0), tactus.drain(handle, &events));
    try expectValue(@as(u64, 0), tactus.statistics(handle).?.dropped);
}

test "AUTO returns a handle whether or not a backend initializes" {
    const handle = tactus.create(tactus.backend_auto) orelse return error.UnexpectedNull;
    defer tactus.close(handle);

    const caps = tactus.capabilities(handle);
    try std.testing.expect(caps.backend_name != null);
    if (caps.backend == tactus.backend_none) {
        try std.testing.expect(caps.unavailable_reason != null);
    } else {
        try std.testing.expect(caps.unavailable_reason == null);
    }
}

test "version constants, events, and helpers are exposed" {
    try expectValue(@as(u32, 3), tactus.version_major);
    try expectValue(@as(u32, 0), tactus.version_minor);
    try expectValue(@as(u32, 0), tactus.version_patch);
    try std.testing.expectEqualStrings("3.0.0", tactus.version_string);

    try expectValue(@as(u32, 1), asU32(tactus.event_device_added));
    try expectValue(@as(u32, 2), asU32(tactus.event_device_removed));
    try expectValue(@as(u32, 3), asU32(tactus.event_control));
    try expectValue(@as(u32, 4), asU32(tactus.event_axis));
    try expectValue(@as(u32, 5), asU32(tactus.event_contact));
    try expectValue(@as(u32, 6), asU32(tactus.event_gesture));
    try expectValue(@as(u32, 7), asU32(tactus.event_text));
    try expectValue(@as(u32, 1 << 2), asU32(tactus.feature_contacts));
    try expectValue(@as(u32, 1 << 3), asU32(tactus.feature_gestures));
    try expectValue(@as(u32, 1 << 4), asU32(tactus.feature_text));
    try expectValue(@as(u32, 1 << 5), asU32(tactus.feature_output));
    try expectValue(@as(u32, 1), asU32(tactus.event_flag_synthetic));
    try expectValue(@as(u32, 2), asU32(tactus.event_flag_resync));
    try expectValue(@as(i32, 1 << 30), tactus.axis_full_scale);

    var event = tactus.Event{
        .timestamp_ns = 1,
        .type = tactus.event_device_added,
        .flags = 0,
        .device_id = 7,
        .control_id = 0,
        .role = tactus.role_none,
        .value = 0,
        .frame = 0,
        .data = .{ .codepoint = 0 },
    };
    try std.testing.expect(tactus.eventIsDeviceAdded(&event));
    try std.testing.expect(!tactus.eventIsDeviceRemoved(&event));
    try std.testing.expect(!tactus.eventIsControl(&event));
    try std.testing.expect(!tactus.eventIsAxis(&event));
    try std.testing.expect(!tactus.eventIsSynthetic(&event));
    try std.testing.expect(!tactus.eventIsResync(&event));

    event.type = tactus.event_device_removed;
    try std.testing.expect(tactus.eventIsDeviceRemoved(&event));
    event.type = tactus.event_control;
    try std.testing.expect(tactus.eventIsControl(&event));
    event.type = tactus.event_axis;
    try std.testing.expect(tactus.eventIsAxis(&event));
    event.type = tactus.event_contact;
    try std.testing.expect(tactus.eventIsContact(&event));
    event.type = tactus.event_gesture;
    try std.testing.expect(tactus.eventIsGesture(&event));
    event.type = tactus.event_text;
    try std.testing.expect(tactus.eventIsText(&event));
    event.flags = tactus.event_flag_synthetic | tactus.event_flag_resync;
    try std.testing.expect(tactus.eventIsSynthetic(&event));
    try std.testing.expect(tactus.eventIsResync(&event));
}

test "output enums are exposed" {
    try expectValue(@as(u32, 2), asU32(tactus.output_kind_led));
}

test "test generic devices, frames, capture neutralization, and resync" {
    const handle = tactus.create(tactus.backend_test) orelse return error.UnexpectedNull;
    defer tactus.close(handle);
    try std.testing.expect(tactus.setCapture(handle, true, true));

    var dev_name: [16:0]u8 = undefined;
    @memcpy(dev_name[0..9], "Zig Mouse");
    dev_name[9] = 0;
    var button_name: [8:0]u8 = undefined;
    @memcpy(button_name[0..4], "Left");
    button_name[4] = 0;

    const controls = [_]TestControlDesc{
        .{
            .kind = tactus.control_kind_button,
            .flags = 0,
            .role = tactus.role_pointer_button_left,
            .usage_page = 1,
            .usage = 0x30,
            .native_type = 1,
            .native_code = 1,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = &button_name,
            .unit = null,
        },
        .{
            .kind = tactus.control_kind_absolute_axis,
            .flags = tactus.control_flag_bipolar,
            .role = tactus.role_gamepad_left_stick_x,
            .usage_page = 1,
            .usage = 0x30,
            .native_type = 2,
            .native_code = 0,
            .min_value = -tactus.axis_full_scale,
            .max_value = tactus.axis_full_scale,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = "Stick X",
            .unit = null,
        },
        .{
            .kind = tactus.control_kind_relative_axis,
            .flags = 0,
            .role = tactus.role_pointer_x,
            .usage_page = 1,
            .usage = 0x30,
            .native_type = 2,
            .native_code = 0,
            .min_value = std.math.minInt(i32),
            .max_value = std.math.maxInt(i32),
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = "Move X",
            .unit = "px",
        },
        .{
            .kind = tactus.control_kind_switch,
            .flags = 0,
            .role = tactus.role_switch_lid,
            .usage_page = 1,
            .usage = 0x82,
            .native_type = 3,
            .native_code = 1,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 1,
            .initial_valid = 1,
            .name = "Lid",
            .unit = null,
        },
        .{
            .kind = tactus.control_kind_hat,
            .flags = 0,
            .role = tactus.role_none,
            .usage_page = 1,
            .usage = 0x39,
            .native_type = 4,
            .native_code = 0,
            .min_value = 0,
            .max_value = 8,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = "Hat",
            .unit = null,
        },
    };

    var desc = TestDeviceDesc{
        .class_flags = asU32(tactus.device_class_pointer) |
            asU32(tactus.device_class_gamepad) |
            asU32(tactus.device_class_switch),
        .vendor_id = 0x1234,
        .product_id = 0x5678,
        .bus = 3,
        .name = &dev_name,
        .controls = &controls,
        .control_count = controls.len,
        .max_contacts = 0,
        .outputs = null,
        .output_count = 0,
    };

    const id = try addDevice(handle, &desc);
    try std.testing.expect(id > 0);

    // Mutating caller-owned strings after registration must not affect state.
    dev_name[0] = 'X';
    button_name[0] = 'X';

    var added_events: [4]tactus.Event = undefined;
    try expectValue(@as(usize, 1), tactus.drain(handle, &added_events));
    try std.testing.expect(tactus.eventIsDeviceAdded(&added_events[0]));
    try expectValue(@as(u32, 0), added_events[0].flags);
    try expectValue(id, added_events[0].device_id);
    try expectValue(@as(u32, 0), added_events[0].control_id);
    try expectValue(tactus.role_none, added_events[0].role);
    try expectValue(@as(u32, 0), added_events[0].frame);
    try std.testing.expect(added_events[0].timestamp_ns > 0);

    const snapshot = tactus.loadDevices(handle) orelse return error.UnexpectedNull;
    defer tactus.unloadDevices(snapshot);
    try expectValue(@as(u32, 1), snapshot.count);
    const dev = tactus.findDevice(snapshot, id) orelse return error.MissingDevice;
    try std.testing.expectEqualStrings("Zig Mouse", tactus.cString(dev.name));
    try expectValue(@as(u32, 0x1234), dev.vendor_id);
    try expectValue(@as(u32, 0x5678), dev.product_id);
    try expectValue(@as(u32, 3), dev.bus);
    try expectValue(@as(u32, 5), dev.control_count);
    try std.testing.expect(tactus.findDevice(snapshot, id + 100) == null);

    const button = tactus.findControl(dev, 1) orelse return error.MissingControl;
    try std.testing.expectEqualStrings("Left", tactus.cString(button.name));
    try expectValue(tactus.control_kind_button, button.kind);
    try expectValue(tactus.role_pointer_button_left, button.role);
    try expectValue(@as(u32, 0), button.flags);
    try expectValue(@as(u32, 0x30), button.usage);
    try expectValue(@as(u32, 1), button.native_code);

    const abs = tactus.findControl(dev, 2) orelse return error.MissingControl;
    try expectValue(tactus.control_kind_absolute_axis, abs.kind);
    try expectValue(tactus.role_gamepad_left_stick_x, abs.role);
    try expectValue(-tactus.axis_full_scale, abs.min_value);
    try expectValue(tactus.axis_full_scale, abs.max_value);
    try std.testing.expect((abs.flags & tactus.control_flag_bipolar) != 0);
    try std.testing.expect((abs.flags & tactus.control_flag_value_valid) == 0);

    const relative = tactus.findControlByRole(dev, tactus.role_pointer_x) orelse
        return error.MissingControl;
    try expectValue(@as(u32, 3), relative.id);
    try expectValue(tactus.control_kind_relative_axis, relative.kind);
    try std.testing.expectEqualStrings("px", tactus.cString(relative.unit));
    try expectValue(@as(i32, 0), relative.value);
    try std.testing.expect((relative.flags & tactus.control_flag_value_valid) == 0);

    const lid = tactus.findControl(dev, 4) orelse return error.MissingControl;
    try expectValue(tactus.control_kind_switch, lid.kind);
    try expectValue(@as(i32, 1), lid.value);
    try std.testing.expect((lid.flags & tactus.control_flag_value_valid) != 0);

    const hat = tactus.findControl(dev, 5) orelse return error.MissingControl;
    try expectValue(tactus.control_kind_hat, hat.kind);
    try expectValue(tactus.role_none, hat.role);
    try std.testing.expect(tactus.findControl(dev, 6) == null);
    const no_role = tactus.findControlByRole(dev, tactus.role_none) orelse
        return error.MissingControl;
    try expectValue(@as(u32, 5), no_role.id);

    const entries = [_]TestFrameEntry{
        .{ .control_id = 1, .value = 1, .flags = 0 },
        .{ .control_id = 2, .value = tactus.axis_full_scale / 2, .flags = 0 },
        .{ .control_id = 3, .value = -7, .flags = 0 },
        .{ .control_id = 4, .value = 0, .flags = 0 },
        .{ .control_id = 5, .value = 99, .flags = 0 },
    };
    try expectValue(@as(c_int, 0), tact_test_submit_frame(handle, id, 0, 0, &entries, entries.len));
    try barrier(handle);

    var live: [8]tactus.Event = undefined;
    try expectValue(@as(usize, 5), tactus.drain(handle, &live));
    const live_ts = live[0].timestamp_ns;
    try std.testing.expect(live_ts > 0);
    for (live[0..5]) |event| {
        try expectValue(live_ts, event.timestamp_ns);
        try expectValue(id, event.device_id);
        try expectValue(@as(u32, 0), event.flags);
        try expectValue(@as(u32, 1), event.frame);
    }

    try std.testing.expect(tactus.eventIsControl(&live[0]));
    try expectValue(@as(u32, 1), live[0].control_id);
    try expectValue(tactus.role_pointer_button_left, live[0].role);
    try expectValue(@as(i32, 1), live[0].value);

    try std.testing.expect(tactus.eventIsAxis(&live[1]));
    try expectValue(@as(u32, 2), live[1].control_id);
    try expectValue(tactus.role_gamepad_left_stick_x, live[1].role);
    try expectValue(@as(i32, tactus.axis_full_scale / 2), live[1].value);

    try std.testing.expect(tactus.eventIsAxis(&live[2]));
    try expectValue(@as(u32, 3), live[2].control_id);
    try expectValue(tactus.role_pointer_x, live[2].role);
    try expectValue(@as(i32, -7), live[2].value);

    try std.testing.expect(tactus.eventIsControl(&live[3]));
    try expectValue(@as(u32, 4), live[3].control_id);
    try expectValue(tactus.role_switch_lid, live[3].role);
    try expectValue(@as(i32, 0), live[3].value);

    try std.testing.expect(tactus.eventIsControl(&live[4]));
    try expectValue(@as(u32, 5), live[4].control_id);
    try expectValue(tactus.role_none, live[4].role);
    try expectValue(@as(i32, 8), live[4].value);

    const after_live = tactus.loadDevices(handle) orelse return error.UnexpectedNull;
    defer tactus.unloadDevices(after_live);
    const live_dev = tactus.findDevice(after_live, id) orelse return error.MissingDevice;
    const live_button = tactus.findControl(live_dev, 1) orelse return error.MissingControl;
    try expectValue(@as(i32, 1), live_button.value);
    try std.testing.expect((live_button.flags & tactus.control_flag_value_valid) != 0);
    const live_abs = tactus.findControl(live_dev, 2) orelse return error.MissingControl;
    try expectValue(@as(i32, tactus.axis_full_scale / 2), live_abs.value);
    try std.testing.expect((live_abs.flags & tactus.control_flag_value_valid) != 0);
    const live_relative = tactus.findControl(live_dev, 3) orelse return error.MissingControl;
    try expectValue(@as(i32, 0), live_relative.value);
    try std.testing.expect((live_relative.flags & tactus.control_flag_value_valid) == 0);
    const live_hat = tactus.findControl(live_dev, 5) orelse return error.MissingControl;
    try expectValue(@as(i32, 8), live_hat.value);

    try std.testing.expect(tactus.setCapture(handle, true, false));
    try barrier(handle);
    var release_events: [8]tactus.Event = undefined;
    try expectValue(@as(usize, 3), tactus.drain(handle, &release_events));
    try std.testing.expect(tactus.eventIsControl(&release_events[0]));
    try std.testing.expect(tactus.eventIsSynthetic(&release_events[0]));
    try expectValue(@as(u32, 1), release_events[0].control_id);
    try expectValue(@as(i32, 0), release_events[0].value);
    try expectValue(@as(u32, 0), release_events[0].frame);
    try std.testing.expect(tactus.eventIsAxis(&release_events[1]));
    try std.testing.expect(tactus.eventIsSynthetic(&release_events[1]));
    try expectValue(@as(u32, 2), release_events[1].control_id);
    try expectValue(@as(i32, 0), release_events[1].value);
    try std.testing.expect(tactus.eventIsControl(&release_events[2]));
    try std.testing.expect(tactus.eventIsSynthetic(&release_events[2]));
    try expectValue(@as(u32, 5), release_events[2].control_id);
    try expectValue(@as(i32, 0), release_events[2].value);

    const resync_entries = [_]TestFrameEntry{
        .{ .control_id = 2, .value = tactus.axis_full_scale / 4, .flags = 0 },
        .{ .control_id = 4, .value = 1, .flags = 0 },
    };
    try expectValue(@as(c_int, 0), tact_test_set_resync(handle, id, &resync_entries, resync_entries.len));
    try std.testing.expect(tactus.setCapture(handle, true, true));
    try barrier(handle);
    var resync_events: [8]tactus.Event = undefined;
    try expectValue(@as(usize, 2), tactus.drain(handle, &resync_events));
    for (resync_events[0..2]) |event| {
        try std.testing.expect(tactus.eventIsSynthetic(&event));
        try std.testing.expect(tactus.eventIsResync(&event));
        try expectValue(tactus.event_flag_synthetic | tactus.event_flag_resync, event.flags);
        try expectValue(id, event.device_id);
        try expectValue(@as(u32, 2), event.frame);
        try std.testing.expect(event.timestamp_ns > 0);
    }
    try std.testing.expect(tactus.eventIsAxis(&resync_events[0]));
    try expectValue(@as(u32, 2), resync_events[0].control_id);
    try expectValue(tactus.role_gamepad_left_stick_x, resync_events[0].role);
    try expectValue(@as(i32, tactus.axis_full_scale / 4), resync_events[0].value);
    try std.testing.expect(tactus.eventIsControl(&resync_events[1]));
    try expectValue(@as(u32, 4), resync_events[1].control_id);
    try expectValue(tactus.role_switch_lid, resync_events[1].role);
    try expectValue(@as(i32, 1), resync_events[1].value);

    try expectValue(@as(c_int, 0), tact_test_remove_device(handle, id));
    var removal_events: [8]tactus.Event = undefined;
    try expectValue(@as(usize, 2), tactus.drain(handle, &removal_events));
    try std.testing.expect(tactus.eventIsAxis(&removal_events[0]));
    try std.testing.expect(tactus.eventIsSynthetic(&removal_events[0]));
    try expectValue(@as(u32, 2), removal_events[0].control_id);
    try expectValue(@as(i32, 0), removal_events[0].value);
    try expectValue(@as(u32, 0), removal_events[0].frame);
    try std.testing.expect(tactus.eventIsDeviceRemoved(&removal_events[1]));
    try expectValue(@as(u32, 0), removal_events[1].flags);
    try expectValue(id, removal_events[1].device_id);
    try expectValue(@as(u32, 0), removal_events[1].control_id);
    try expectValue(@as(i32, 0), removal_events[1].value);
    try expectValue(@as(u32, 0), removal_events[1].frame);

    const empty = tactus.loadDevices(handle) orelse return error.UnexpectedNull;
    defer tactus.unloadDevices(empty);
    try expectValue(@as(u32, 0), empty.count);
    try std.testing.expect(tactus.findDevice(empty, id) == null);
}

test "device snapshots survive removal and handle destruction" {
    const handle = tactus.create(tactus.backend_test) orelse return error.UnexpectedNull;

    const controls = [_]TestControlDesc{
        .{
            .kind = tactus.control_kind_button,
            .flags = 0,
            .role = tactus.role_key_a,
            .usage_page = 0x07,
            .usage = 0x04,
            .native_type = 1,
            .native_code = 4,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = "A",
            .unit = null,
        },
    };
    const desc = TestDeviceDesc{
        .class_flags = asU32(tactus.device_class_keyboard),
        .vendor_id = 1,
        .product_id = 2,
        .bus = 3,
        .name = "Owned Keyboard",
        .controls = &controls,
        .control_count = controls.len,
        .max_contacts = 0,
        .outputs = null,
        .output_count = 0,
    };
    const id = try addDevice(handle, &desc);
    const list = tactus.loadDevices(handle) orelse return error.UnexpectedNull;
    defer tactus.unloadDevices(list);

    try expectValue(@as(c_int, 0), tact_test_remove_device(handle, id));
    tactus.close(handle);

    try expectValue(@as(u32, 1), list.count);
    const dev = tactus.findDevice(list, id) orelse return error.MissingDevice;
    try std.testing.expectEqualStrings("Owned Keyboard", tactus.cString(dev.name));
    const key = tactus.findControlByRole(dev, tactus.role_key_a) orelse
        return error.MissingControl;
    try expectValue(@as(u32, 1), key.id);
    try std.testing.expectEqualStrings("A", tactus.cString(key.name));
    try expectValue(@as(u32, 0x04), key.usage);
    try expectValue(tactus.control_kind_button, key.kind);
}

test "caller-driven configuration drives test input on the owner thread" {
    var config = tactus.configDefault();
    config.backend = tactus.backend_test;
    config.caller_driven = 1;
    config.ring_capacity = 128;
    const handle = tactus.open(&config) orelse return error.UnexpectedNull;
    defer tactus.close(handle);
    const info = tactus.capabilities(handle);
    try expectValue(tactus.backend_test, info.backend);
    try std.testing.expect(tactus.setCapture(handle, true, true));

    const controls = [_]TestControlDesc{
        .{
            .kind = tactus.control_kind_button,
            .flags = 0,
            .role = tactus.role_key_a,
            .usage_page = 0x07,
            .usage = 0x04,
            .native_type = 1,
            .native_code = 4,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = "A",
            .unit = null,
        },
    };
    const desc = TestDeviceDesc{
        .class_flags = asU32(tactus.device_class_keyboard),
        .vendor_id = 1,
        .product_id = 2,
        .bus = 3,
        .name = "Caller-driven Keyboard",
        .controls = &controls,
        .control_count = controls.len,
        .max_contacts = 0,
        .outputs = null,
        .output_count = 0,
    };
    const id = try addDevice(handle, &desc);
    const event = tactus.waitEvent(handle, 0) orelse return error.UnexpectedNull;
    try expectValue(tactus.event_device_added, event.type);
    try expectValue(id, event.device_id);
    try std.testing.expect(tactus.waitEvent(handle, 0) == null);
}

test "timed drain, statistics, backend info, and preferred selection" {
    const handle = tactus.create(tactus.backend_test) orelse return error.UnexpectedNull;
    defer tactus.close(handle);
    try std.testing.expect(tactus.setCapture(handle, true, true));

    const controls = [_]TestControlDesc{
        .{
            .kind = tactus.control_kind_button,
            .flags = 0,
            .role = tactus.role_key_a,
            .usage_page = 0x07,
            .usage = 0x04,
            .native_type = 1,
            .native_code = 4,
            .min_value = 0,
            .max_value = 1,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = "A",
            .unit = null,
        },
    };
    const desc = TestDeviceDesc{
        .class_flags = asU32(tactus.device_class_keyboard),
        .vendor_id = 1,
        .product_id = 2,
        .bus = 3,
        .name = "Timed Keyboard",
        .controls = &controls,
        .control_count = controls.len,
        .max_contacts = 0,
        .outputs = null,
        .output_count = 0,
    };
    const id = try addDevice(handle, &desc);
    try barrier(handle);
    try expectValue(@as(c_int, 0), tact_test_submit_frame(
        handle,
        id,
        4242,
        0,
        &.{.{ .control_id = 1, .value = 1, .flags = 0 }},
        1,
    ));
    try barrier(handle);
    var events: [8]tactus.Event = undefined;
    var times: [8]tactus.EventTime = undefined;
    const count = tactus.drainTimed(handle, &events, &times);
    try expectValue(@as(usize, 2), count);
    try expectValue(tactus.event_device_added, events[0].type);
    try expectValue(tactus.event_control, events[1].type);
    try expectValue(@as(u64, 4242), events[1].timestamp_ns);
    try expectValue(@as(u64, 4242), times[1].event_ns);
    try expectValue(@as(u32, tactus.timestamp_source_receipt), times[1].source);
    try expectValue(@as(u64, 1), times[0].sequence);
    try expectValue(@as(u64, 2), times[1].sequence);
    try std.testing.expect(times[1].receipt_ns >= times[1].event_ns);

    const stats = tactus.statistics(handle) orelse return error.UnexpectedNull;
    try expectValue(@as(u64, 2), stats.enqueued);
    try expectValue(@as(u64, 0), stats.dropped);
    try expectValue(@as(u32, 2048), stats.ring_capacity);
    try expectValue(@as(u64, 0), stats.ring_occupancy);
    try expectValue(@as(u32, tactus.timestamp_source_receipt), stats.last_source);

    const info = tactus.capabilities(handle);
    try expectValue(tactus.backend_test, info.requested);
    try expectValue(tactus.backend_test, info.backend);
    try std.testing.expectEqualStrings("test", tactus.cString(info.backend_name));
    try expectValue(@as(u32, 0), info.fallback_attempts);
    try std.testing.expect(tactus.cString(info.diagnostics).len > 0);

    const candidates = [_]tactus.Backend{tactus.backend_test};
    const preferred = tactus.createPreferred(&candidates) orelse return error.UnexpectedNull;
    defer tactus.close(preferred);
    const preferred_caps = tactus.capabilities(preferred);
    try expectValue(tactus.backend_test, preferred_caps.backend);

    var invalid = tactus.configDefault();
    invalid.preferred_count = 1;
    try std.testing.expect(tactus.open(&invalid) == null);
}
