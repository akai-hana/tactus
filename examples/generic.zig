const std = @import("std");
const tactus = @import("tactus");

fn printDevices(input: *tactus.Handle) void {
    const list = tactus.loadDevices(input) orelse {
        std.debug.print("tactus: snapshot allocation failed\n", .{});
        return;
    };
    defer tactus.unloadDevices(list);

    std.debug.print("devices: {d}\n", .{list.count});
    var i: u32 = 0;
    while (i < list.count) : (i += 1) {
        const device = &list.items[i];
        std.debug.print("  [{d}] {s} ({d} controls)\n", .{
            device.id,
            tactus.cString(device.name),
            device.control_count,
        });
        var j: u32 = 0;
        while (j < device.control_count) : (j += 1) {
            const control = &device.controls[j];
            std.debug.print("    control {d}: {s} value={d} flags=0x{x}\n", .{
                control.id,
                tactus.cString(control.name),
                control.value,
                control.flags,
            });
        }
    }
}

fn describeControl(
    input: *tactus.Handle,
    device_id: u32,
    control_id: u32,
) void {
    // Demo only: cache snapshots and refresh on add/remove in a real app.
    const list = tactus.loadDevices(input) orelse return;
    defer tactus.unloadDevices(list);

    const device = tactus.findDevice(list, device_id) orelse return;
    const control = tactus.findControl(device, control_id) orelse return;
    std.debug.print(
        "control {d}/{d}: kind={d} role={d} native={d}:0x{x} usage=0x{x}:0x{x}\n",
        .{
            device_id,
            control_id,
            control.kind,
            control.role,
            control.native_type,
            control.native_code,
            control.usage_page,
            control.usage,
        },
    );
}

pub fn main() void {
    const input = tactus.open(null) orelse {
        std.debug.print("tactus: allocation or backend selection failed\n", .{});
        return;
    };
    defer tactus.close(input);

    const caps = tactus.capabilities(input);
    if (caps.backend == tactus.backend_none) {
        std.debug.print("tactus unavailable: {s}\n", .{
            tactus.cString(caps.unavailable_reason),
        });
        return;
    }
    std.debug.print("tactus {s} on {s}\n", .{
        tactus.version_string,
        tactus.cString(caps.backend_name),
    });

    printDevices(input);
    if (!tactus.setCapture(input, true, true)) return;

    var events: [64]tactus.Event = undefined;
    var tick: u32 = 0;
    while (tick < 1000) : (tick += 1) {
        while (true) {
            const n = tactus.drain(input, &events);
            if (n == 0) break;
            for (events[0..n]) |*event| {
                if (tactus.eventIsDeviceAdded(event)) {
                    std.debug.print("added device {d}\n", .{event.device_id});
                } else if (tactus.eventIsDeviceRemoved(event)) {
                    std.debug.print("removed device {d}\n", .{event.device_id});
                } else if (tactus.eventIsControl(event)) {
                    if (event.role == tactus.role_key_w and event.value != 0) {
                        std.debug.print("W down\n", .{});
                    } else if (event.role == tactus.role_gamepad_south) {
                        std.debug.print("south={d}\n", .{event.value});
                    } else if (event.role == tactus.role_none) {
                        describeControl(input, event.device_id, event.control_id);
                    }
                } else if (tactus.eventIsAxis(event)) {
                    if (event.role == tactus.role_pointer_x) {
                        std.debug.print("pointer dx={d}\n", .{event.value});
                    } else if (event.role == tactus.role_gamepad_left_stick_x) {
                        std.debug.print("stick x={d}\n", .{event.value});
                    } else if (event.role == tactus.role_none) {
                        describeControl(input, event.device_id, event.control_id);
                    }
                }
            }
        }
    }

    const dropped = if (tactus.statistics(input)) |stats| stats.dropped else 0;
    if (dropped != 0) {
        std.debug.print("tactus: dropped {d} events; reload a snapshot\n", .{dropped});
    }

    _ = tactus.setCapture(input, false, false);
}
