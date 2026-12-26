// SPDX-License-Identifier: MPL-2.0
const std = @import("std");

const c_flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Wpedantic" };
const core_sources = &.{ "src/tactus.c", "src/tactus_fake.c", "src/tactus_hid.c" };

const BackendOptions = struct {
    x11: bool = true,
    wayland: bool = true,
    evdev: bool = true,
};

fn pkgConfigAtLeast(
    b: *std.Build,
    package: []const u8,
    version_flag: []const u8,
) bool {
    return switch (b.runFallible(
        &.{ "pkg-config", version_flag, package },
        .{ .stderr_behavior = .ignore },
    )) {
        .success => true,
        else => false,
    };
}

fn addPlatformBackend(
    target: std.Build.ResolvedTarget,
    module: *std.Build.Module,
    options: BackendOptions,
    libinput_has_bustype: bool,
) void {
    switch (target.result.os.tag) {
        .linux => {
            if (options.x11) {
                module.addCSourceFiles(.{
                    .files = &.{"src/tactus_x11.c"},
                    .flags = c_flags,
                });
                module.addCMacro("TACTUS_HAS_X11", "1");
                module.linkSystemLibrary("X11", .{});
                module.linkSystemLibrary("Xi", .{});
            }
            if (options.evdev) {
                module.addCSourceFiles(.{
                    .files = &.{"src/tactus_evdev.c"},
                    .flags = c_flags,
                });
                module.addCMacro("TACTUS_HAS_EVDEV", "1");
            }
            if (options.wayland) {
                module.addCSourceFiles(.{
                    .files = &.{"src/tactus_wayland.c"},
                    .flags = c_flags,
                });
                module.addCMacro("TACTUS_HAS_WAYLAND", "1");
                if (libinput_has_bustype) {
                    module.addCMacro("TACTUS_LIBINPUT_HAS_BUSTYPE", "1");
                }
                module.linkSystemLibrary("input", .{});
                // Ubuntu's `udev.pc` is empty; link libudev directly.
                module.linkSystemLibrary("udev", .{ .use_pkg_config = .no });
            }
            module.linkSystemLibrary("pthread", .{});
        },
        .windows => {
            module.addCSourceFiles(.{
                .files = &.{"src/tactus_win32.c"},
                .flags = c_flags,
            });
            module.addCMacro("TACTUS_HAS_WIN32", "1");
            module.linkSystemLibrary("user32", .{});
            module.linkSystemLibrary("hid", .{});
        },
        .macos => {
            module.addCSourceFiles(.{
                .files = &.{"src/tactus_macos.c"},
                .flags = c_flags,
            });
            module.addCMacro("TACTUS_HAS_MACOS", "1");
            module.linkFramework("IOKit", .{});
            module.linkFramework("CoreFoundation", .{});
            module.linkFramework("Carbon", .{});
            module.linkFramework("CoreServices", .{});
            module.linkFramework("Foundation", .{});
            module.linkFramework("GameController", .{});
            module.linkSystemLibrary("objc", .{});
        },
        else => {},
    }
}

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    const backend_options = BackendOptions{
        .x11 = b.option(
            bool,
            "x11",
            "Build the X11/XInput2 backend on Linux (default: true)",
        ) orelse true,
        .wayland = b.option(
            bool,
            "wayland",
            "Build the libinput/udev Wayland backend on Linux (default: true)",
        ) orelse true,
        .evdev = b.option(
            bool,
            "evdev",
            "Build the evdev backend on Linux (default: true)",
        ) orelse true,
    };
    const libinput_has_bustype =
        target.result.os.tag == .linux and backend_options.wayland and
        pkgConfigAtLeast(b, "libinput", "--atleast-version=1.26");

    // Zig 0.17 removed @cImport; translate the public header into a module.
    const translate_c = b.addTranslateC(.{
        .root_source_file = b.path("include/tactus.h"),
        .target = target,
        .optimize = optimize,
    });
    translate_c.addIncludePath(b.path("include"));
    const c_mod = translate_c.addModule("tactus_c");

    // Zig module: imports the translated header and carries the C sources and
    // the target-appropriate platform backend + system libraries.
    const mod = b.addModule("tactus", .{
        .root_source_file = b.path("bindings/tactus.zig"),
        .target = target,
        .optimize = optimize,
        .link_libc = true,
    });
    mod.addImport("tactus_c", c_mod);
    mod.addIncludePath(b.path("include"));
    mod.addCSourceFiles(.{ .files = core_sources, .flags = c_flags });
    addPlatformBackend(target, mod, backend_options, libinput_has_bustype);

    // Static C library for non-Zig consumers / installation.
    const lib_mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
    });
    lib_mod.addIncludePath(b.path("include"));
    lib_mod.addCSourceFiles(.{ .files = core_sources, .flags = c_flags });
    addPlatformBackend(target, lib_mod, backend_options, libinput_has_bustype);
    const lib = b.addLibrary(.{
        .name = "tactus",
        .linkage = .static,
        .root_module = lib_mod,
    });
    b.installArtifact(lib);
    lib.installHeader(b.path("include/tactus.h"), "tactus.h");
    b.installDirectory(.{
        .source_dir = b.path("man"),
        .install_dir = .prefix,
        .install_subdir = "share/man/man3",
        .include_extensions = &.{".3"},
    });

    // Zig binding tests.
    const zig_tests = b.addTest(.{
        .root_module = b.createModule(.{
            .root_source_file = b.path("tests/tactus_zig_test.zig"),
            .target = target,
            .optimize = optimize,
        }),
    });
    zig_tests.root_module.addImport("tactus", mod);
    const run_zig_tests = b.addRunArtifact(zig_tests);

    // C tests compile the core, fake backend, platform backend, and test file.
    const c_tests = b.addExecutable(.{
        .name = "test_tactus",
        .root_module = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
        }),
    });
    c_tests.root_module.addIncludePath(b.path("include"));
    c_tests.root_module.addCMacro("TACTUS_ENABLE_TEST_HOOKS", "1");
    c_tests.root_module.addCSourceFiles(.{
        .files = &.{ "src/tactus.c", "src/tactus_fake.c", "src/tactus_hid.c", "tests/test_tactus.c" },
        .flags = c_flags,
    });
    addPlatformBackend(target, c_tests.root_module, backend_options, libinput_has_bustype);
    const run_c_tests = b.addRunArtifact(c_tests);

    const test_step = b.step("test", "Run C and Zig tests");
    test_step.dependOn(&run_zig_tests.step);
    test_step.dependOn(&run_c_tests.step);

    // Compile the generic Zig example as part of the test build so binding
    // changes cannot silently break documented usage.
    const example = b.addExecutable(.{
        .name = "tactus-example",
        .root_module = b.createModule(.{
            .root_source_file = b.path("examples/generic.zig"),
            .target = target,
            .optimize = optimize,
        }),
    });
    example.root_module.addImport("tactus", mod);
    const example_step = b.step("example", "Build the generic Zig example");
    example_step.dependOn(&example.step);
    test_step.dependOn(&example.step);

    if (target.result.os.tag == .linux) {
        const uinput_tests = b.addExecutable(.{
            .name = "test_uinput",
            .root_module = b.createModule(.{
                .target = target,
                .optimize = optimize,
                .link_libc = true,
            }),
        });
        uinput_tests.root_module.addIncludePath(b.path("include"));
        uinput_tests.root_module.addCMacro("TACTUS_ENABLE_TEST_HOOKS", "1");
        uinput_tests.root_module.addCSourceFiles(.{
            .files = &.{ "src/tactus.c", "src/tactus_fake.c", "src/tactus_hid.c", "tests/test_uinput.c" },
            .flags = c_flags,
        });
        addPlatformBackend(target, uinput_tests.root_module, backend_options, libinput_has_bustype);
        const run_uinput_tests = b.addRunArtifact(uinput_tests);
        test_step.dependOn(&run_uinput_tests.step);
    }
}
