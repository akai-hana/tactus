// SPDX-License-Identifier: MPL-2.0
const std = @import("std");

const c_flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Wpedantic" };
const manifest = @embedFile("src/backends.manifest");

const ManifestBackend = struct {
    id: []const u8,
    sources: []const u8,
    define: []const u8,
    cmake_os: []const u8,
    zig_os: []const u8,
    libs: []const u8,
    cond_defs: []const u8,
};

const Manifest = struct {
    core: [core_count][]const u8,
    backends: [backend_count]ManifestBackend,
};

fn countPrefix(comptime prefix: []const u8) usize {
    @setEvalBranchQuota(100000);
    comptime var n: usize = 0;
    comptime var lines = std.mem.splitScalar(u8, manifest, '\n');
    comptime while (lines.next()) |line| {
        if (std.mem.startsWith(u8, line, prefix)) n += 1;
    };
    return n;
}

const core_count = countPrefix("core|");
const backend_count = countPrefix("backend|");

fn parseManifest() Manifest {
    @setEvalBranchQuota(100000);
    comptime var core_buf: [core_count][]const u8 = undefined;
    comptime var backend_buf: [backend_count]ManifestBackend = undefined;
    comptime var core_n: usize = 0;
    comptime var backend_n: usize = 0;
    comptime var lines = std.mem.splitScalar(u8, manifest, '\n');
    comptime while (lines.next()) |line| {
        if (line.len == 0 or line[0] == '#') continue;
        if (std.mem.startsWith(u8, line, "core|")) {
            var parts = std.mem.splitScalar(u8, line, '|');
            _ = parts.next();
            core_buf[core_n] = parts.next().?;
            core_n += 1;
        } else if (std.mem.startsWith(u8, line, "backend|")) {
            var parts = std.mem.splitScalar(u8, line, '|');
            _ = parts.next();
            backend_buf[backend_n] = .{
                .id = parts.next().?,
                .sources = parts.next().?,
                .define = parts.next().?,
                .cmake_os = parts.next().?,
                .zig_os = parts.next().?,
                .libs = parts.next().?,
                .cond_defs = parts.next().?,
            };
            backend_n += 1;
        }
    };
    return .{ .core = core_buf, .backends = backend_buf };
}

const manifest_data = parseManifest();

const BackendOptions = struct {
    x11: bool = true,
    wayland: bool = true,
    evdev: bool = true,
    win32: bool = true,
    macos: bool = true,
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

fn backendEnabled(id: []const u8, options: BackendOptions) bool {
    if (std.mem.eql(u8, id, "x11")) return options.x11;
    if (std.mem.eql(u8, id, "wayland")) return options.wayland;
    if (std.mem.eql(u8, id, "evdev")) return options.evdev;
    if (std.mem.eql(u8, id, "win32")) return options.win32;
    if (std.mem.eql(u8, id, "macos")) return options.macos;
    return true;
}

fn osMatches(zig_os: []const u8, tag: std.Target.Os.Tag) bool {
    if (std.mem.eql(u8, zig_os, "any")) return true;
    if (std.mem.eql(u8, zig_os, "linux")) return tag == .linux;
    if (std.mem.eql(u8, zig_os, "windows")) return tag == .windows;
    if (std.mem.eql(u8, zig_os, "macos")) return tag == .macos;
    return false;
}

fn addPlatformBackends(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    module: *std.Build.Module,
    options: BackendOptions,
) void {
    inline for (manifest_data.backends) |backend| {
        if (backendEnabled(backend.id, options) and
            osMatches(backend.zig_os, target.result.os.tag))
        {
            var ok = true;
            var libs = std.mem.splitScalar(u8, backend.libs, ',');
            while (libs.next()) |token| {
                if (token.len == 0) continue;
                if (std.mem.eql(u8, token, "pthread")) {
                    module.linkSystemLibrary("pthread", .{});
                } else if (std.mem.eql(u8, token, "user32") or
                    std.mem.eql(u8, token, "hid"))
                {
                    module.linkSystemLibrary(token, .{});
                } else if (std.mem.eql(u8, token, "x11")) {
                    module.linkSystemLibrary("X11", .{});
                } else if (std.mem.eql(u8, token, "xi")) {
                    module.linkSystemLibrary("Xi", .{});
                } else if (std.mem.eql(u8, token, "macos-frameworks")) {
                    module.linkFramework("IOKit", .{});
                    module.linkFramework("CoreFoundation", .{});
                    module.linkFramework("Carbon", .{});
                    module.linkFramework("CoreServices", .{});
                    module.linkFramework("Foundation", .{});
                    module.linkFramework("GameController", .{});
                } else if (std.mem.eql(u8, token, "objc")) {
                    module.linkSystemLibrary("objc", .{});
                } else if (std.mem.startsWith(u8, token, "pkg:")) {
                    const spec = token[4..];
                    var name: []const u8 = spec;
                    var req: []const u8 = "0";
                    if (std.mem.indexOfScalar(u8, spec, '>')) |idx| {
                        name = spec[0..idx];
                        if (idx + 2 < spec.len) req = spec[idx + 2 ..];
                    }
                    const flag = b.fmt("--atleast-version={s}", .{req});
                    if (!pkgConfigAtLeast(b, name, flag)) {
                        ok = false;
                    } else if (std.mem.eql(u8, name, "libinput")) {
                        module.linkSystemLibrary("input", .{});
                    } else if (std.mem.eql(u8, name, "libudev")) {
                        module.linkSystemLibrary("udev", .{ .use_pkg_config = .no });
                    } else if (std.mem.startsWith(u8, name, "lib")) {
                        module.linkSystemLibrary(name[3..], .{});
                    } else {
                        module.linkSystemLibrary(name, .{});
                    }
                }
            }
            if (ok and backend.cond_defs.len > 0) {
                var conds = std.mem.splitScalar(u8, backend.cond_defs, ',');
                while (conds.next()) |cond| {
                    if (cond.len == 0) continue;
                    if (std.mem.indexOfScalar(u8, cond, ':')) |colon| {
                        const version_spec = cond[0..colon];
                        const def = cond[colon + 1 ..];
                        if (std.mem.indexOf(u8, version_spec, ">=")) |at| {
                            const name = version_spec[0..at];
                            const req = version_spec[at + 2 ..];
                            const flag = b.fmt("--atleast-version={s}", .{req});
                            if (pkgConfigAtLeast(b, name, flag)) {
                                module.addCMacro(def, "1");
                            }
                        }
                    }
                }
            }
            if (ok) {
                var sources = std.mem.splitScalar(u8, backend.sources, ',');
                while (sources.next()) |source| {
                    if (source.len == 0) continue;
                    const files = [1][]const u8{source};
                    module.addCSourceFiles(.{ .files = &files, .flags = c_flags });
                }
                module.addCMacro(backend.define, "1");
            }
        }
    }
}

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    const backend_options = BackendOptions{
        .x11 = b.option(
            bool,
            "TACTUS_ENABLE_X11",
            "Build the X11/XInput2 backend (Linux, default: true)",
        ) orelse b.option(
            bool,
            "x11",
            "Deprecated alias for TACTUS_ENABLE_X11",
        ) orelse true,
        .wayland = b.option(
            bool,
            "TACTUS_ENABLE_WAYLAND",
            "Build the libinput/udev Wayland backend (Linux, default: true)",
        ) orelse b.option(
            bool,
            "wayland",
            "Deprecated alias for TACTUS_ENABLE_WAYLAND",
        ) orelse true,
        .evdev = b.option(
            bool,
            "TACTUS_ENABLE_EVDEV",
            "Build the evdev backend (Linux, default: true)",
        ) orelse b.option(
            bool,
            "evdev",
            "Deprecated alias for TACTUS_ENABLE_EVDEV",
        ) orelse true,
        .win32 = b.option(
            bool,
            "TACTUS_ENABLE_WIN32",
            "Build the Win32 raw-input backend (Windows, default: true)",
        ) orelse true,
        .macos = b.option(
            bool,
            "TACTUS_ENABLE_MACOS",
            "Build the macOS IOHID backend (macOS, default: true)",
        ) orelse true,
    };

    // Zig 0.17 removed @cImport; translate the main public header for Zig
    // bindings. Backend authors include <tactus_backend.h> directly in C.
    const translate_c = b.addTranslateC(.{
        .root_source_file = b.path("bindings/tactus_zig.h"),
        .target = target,
        .optimize = optimize,
    });
    translate_c.addIncludePath(b.path("include"));
    const c_mod = translate_c.addModule("tactus_c");

    const mod = b.addModule("tactus", .{
        .root_source_file = b.path("bindings/tactus.zig"),
        .target = target,
        .optimize = optimize,
        .link_libc = true,
    });
    mod.addImport("tactus_c", c_mod);
    mod.addIncludePath(b.path("include"));
    mod.addCSourceFiles(.{ .files = &manifest_data.core, .flags = c_flags });
    addPlatformBackends(b, target, mod, backend_options);

    // Static C library for CMake-less C consumers. Zig installation is
    // intentionally static lib + headers + man page; CMake/pkg-config metadata
    // is installed by the CMake build (see README).
    const lib_mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
    });
    lib_mod.addIncludePath(b.path("include"));
    lib_mod.addCSourceFiles(.{ .files = &manifest_data.core, .flags = c_flags });
    addPlatformBackends(b, target, lib_mod, backend_options);
    const lib = b.addLibrary(.{
        .name = "tactus",
        .linkage = .static,
        .root_module = lib_mod,
    });
    b.installArtifact(lib);
    for ([_][]const u8{
        "tactus.h",
        "tactus_backend.h",
        "tactus_fake.h",
    }) |header| {
        lib.installHeader(b.path(b.fmt("include/{s}", .{header})), header);
    }
    b.installDirectory(.{
        .source_dir = b.path("man"),
        .install_dir = .prefix,
        .install_subdir = "share/man/man3",
        .include_extensions = &.{".3"},
    });

    const zig_tests = b.addTest(.{
        .root_module = b.createModule(.{
            .root_source_file = b.path("tests/tactus_zig_test.zig"),
            .target = target,
            .optimize = optimize,
        }),
    });
    zig_tests.root_module.addImport("tactus", mod);
    const run_zig_tests = b.addRunArtifact(zig_tests);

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
        .files = &manifest_data.core,
        .flags = c_flags,
    });
    const test_file = [1][]const u8{"tests/test_tactus.c"};
    c_tests.root_module.addCSourceFiles(.{
        .files = &test_file,
        .flags = c_flags,
    });
    addPlatformBackends(b, target, c_tests.root_module, backend_options);
    const run_c_tests = b.addRunArtifact(c_tests);

    const test_step = b.step("test", "Run C and Zig tests");
    test_step.dependOn(&run_zig_tests.step);
    test_step.dependOn(&run_c_tests.step);

    const test_fake_public = b.addExecutable(.{
        .name = "test_fake_public",
        .root_module = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
        }),
    });
    test_fake_public.root_module.addIncludePath(b.path("include"));
    test_fake_public.root_module.addCSourceFiles(.{
        .files = &manifest_data.core,
        .flags = c_flags,
    });
    const fake_public_file = [1][]const u8{"tests/test_fake_public.c"};
    test_fake_public.root_module.addCSourceFiles(.{
        .files = &fake_public_file,
        .flags = c_flags,
    });
    addPlatformBackends(b, target, test_fake_public.root_module, backend_options);
    test_step.dependOn(&b.addRunArtifact(test_fake_public).step);

    const test_custom_backend = b.addExecutable(.{
        .name = "test_custom_backend",
        .root_module = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
        }),
    });
    test_custom_backend.root_module.addIncludePath(b.path("include"));
    test_custom_backend.root_module.addCSourceFiles(.{
        .files = &manifest_data.core,
        .flags = c_flags,
    });
    const custom_backend_file = [1][]const u8{"tests/test_custom_backend.c"};
    test_custom_backend.root_module.addCSourceFiles(.{
        .files = &custom_backend_file,
        .flags = c_flags,
    });
    addPlatformBackends(b, target, test_custom_backend.root_module, backend_options);
    test_step.dependOn(&b.addRunArtifact(test_custom_backend).step);

    const example = b.addExecutable(.{
        .name = "tactus-example",
        .root_module = b.createModule(.{
            .root_source_file = b.path("examples/generic.zig"),
            .target = target,
            .optimize = optimize,
        }),
    });
    example.root_module.addImport("tactus", mod);
    const example_step = b.step("example", "Build the C and Zig examples");
    example_step.dependOn(&example.step);
    test_step.dependOn(&example.step);

    inline for ([_][]const u8{ "generic", "capture" }) |example_name| {
        const c_example = b.addExecutable(.{
            .name = b.fmt("example_{s}", .{example_name}),
            .root_module = b.createModule(.{
                .target = target,
                .optimize = optimize,
                .link_libc = true,
            }),
        });
        c_example.root_module.addIncludePath(b.path("include"));
        c_example.root_module.addCSourceFiles(.{
            .files = &manifest_data.core,
            .flags = c_flags,
        });
        const example_file = [1][]const u8{b.fmt("examples/{s}.c", .{example_name})};
        c_example.root_module.addCSourceFiles(.{
            .files = &example_file,
            .flags = c_flags,
        });
        addPlatformBackends(b, target, c_example.root_module, backend_options);
        example_step.dependOn(&c_example.step);
        test_step.dependOn(&c_example.step);
    }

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
            .files = &manifest_data.core,
            .flags = c_flags,
        });
        const uinput_file = [1][]const u8{"tests/test_uinput.c"};
        uinput_tests.root_module.addCSourceFiles(.{
            .files = &uinput_file,
            .flags = c_flags,
        });
        addPlatformBackends(b, target, uinput_tests.root_module, backend_options);
        const run_uinput_tests = b.addRunArtifact(uinput_tests);
        test_step.dependOn(&run_uinput_tests.step);
    }
}
