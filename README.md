# Tactus

Tactus is a small, app-neutral C library that acquires raw input on a
dedicated thread and delivers timestamped, normalized devices, controls, and
events through a bounded lock-free SPSC ring. It is a transport layer: action
bindings, deadzones, calibration, and IME composition stay in the application.

The complete API contract lives in the installed headers and `tactus(3)`:

- `tactus.h` — core handles, types, events, capture, snapshots, outputs, and
  structured feature queries.
- `tactus_backend.h` — optional out-of-tree backend ABI and registration.
- `tactus_fake.h` — optional deterministic test seam.

## Model

A **device** is one logical input device exposed by a backend, with a
session-scoped nonzero `device_id`, metadata, controls, and optional outputs.
A **control** is one addressable input on a device, with a device-local
one-based `control_id`, kind, range/neutral value, and optional semantic
`role`. An **event** refers to a device/control and carries a timestamp,
value, per-report `frame`, and flags. Events from one report share a timestamp
and frame. `SYNTHETIC` marks generated neutralization/state and `RESYNC` marks
state-query resynchronization.

Controls are authoritative; device class flags are hints. Physical roles are
layout-independent; optional `TACT_EVENT_TEXT` carries active-layout Unicode
scalars separately. Fixed-point values use `TACT_AXIS_FULL_SCALE` (1 << 30):
bipolar absolute axes span ±FULL_SCALE with no deadzone, unilateral axes
[0, FULL_SCALE], contacts use normalized coordinates and tilt, and relative
axes carry raw backend deltas (wheels use 120 units per detent where known).

## Backends and capabilities

AUTO tries current-platform backends in order — Linux Wayland → X11 XI2 →
evdev, Windows Win32, macOS IOHID — followed by active registered backends in
descending `auto_priority`. A failed start advances to the next candidate and
the diagnostic chain is available from `tact_backend_info_get()`. If all
candidates fail, AUTO returns a usable `TACT_BACKEND_NONE` handle with a
reason. Explicit `NONE` also returns a silent valid handle; an explicit
compiled backend that fails initialization, or an uncompiled/invalid selector,
returns `NULL`. `tact_create_ex()` reports why.

| Backend | Hotplug | State query | Contacts | Gestures | Text | Output | Frame grouping | Gamepad | Active-layout text | LED | Rumble | Report |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `TACT_BACKEND_EVDEV` | yes | yes | yes | — | — | yes | yes | yes | — | yes | yes | — |
| `TACT_BACKEND_WAYLAND` | yes | — | yes | yes | — | yes | yes | — | — | yes | yes | — |
| `TACT_BACKEND_X11_XI2` | yes | — | yes | — | yes | — | yes | — | yes | — | — | — |
| `TACT_BACKEND_WIN32` | yes | — | yes | — | yes | yes | yes | yes | yes | yes | yes | yes |
| `TACT_BACKEND_MACOS_HID` | yes | — | yes | — | yes | yes | yes | yes | yes | yes | — | yes |
| `TACT_BACKEND_FAKE` | yes | yes | yes | yes | yes | yes | yes | yes | yes | yes | yes | yes |

The same bits are exposed as `TACT_FEATURE_*` (legacy `TACT_CAP_*` aliases
cover the first six); `tact_features_get()` distinguishes compiled support,
selected-backend availability, and current device metadata, and
`tact_device_features_get()` reports per-device contacts/gamepad/output
support. Unknown features are visible through capability bits rather than
prose.

Platform details and current limitations:

- **Linux evdev** reads `/dev/input/event*` without grabbing (needs read
  permission); uses inotify hotplug and kernel timestamps (1000 ns resolution),
  falling back to receipt timing on ioctl failure. Broadest coverage, including
  gamepads, contacts, state query, LED, and rumble. No text or gestures.
- **Linux Wayland** uses libinput ≥ 1.19 and libudev against the Linux input
  stack (needs event-node read permission). It covers pointer/keyboard/tablet/
  touch and touchpad swipe/pinch/hold gestures, LEDs, and rumble, but not
  gamepads, joysticks, text, or state-query resync.
- **Linux X11** requires XInput2 2.1 (2.2 for contacts). It maps slave
  devices, scroll/absolute valuators, XIM text with dead keys, and hotplug; it
  has no output/state-query/gesture support and uses receipt timestamps.
- **Windows Win32** uses Raw Input, the Windows HID parser, optional
  XInput/WinRT gamepads, active-layout text with dead keys, contacts, and HID
  outputs. Only one window per process can receive a raw device class;
  absolute mouse reports are ignored and timestamps are receipt-based.
- **macOS** uses IOHIDManager (requires Input Monitoring permission) and an
  optional GameController adapter. It supports contacts, Carbon active-layout
  text, LED/report outputs, gamepads, and converted kernel timestamps; rumble
  is not implemented.
- **Fake** is explicit-only (`tact_create(TACT_BACKEND_FAKE)`), never selected
  by AUTO, and exposes a deterministic asynchronous command seam via
  `tactus_fake.h`.

The **custom backend** interface lets out-of-tree code add or replace a
backend without editing public enums, core dispatch, or build source lists.
Register a `tact_backend_desc` and `tact_backend_ops` table from
`tactus_backend.h`, then create with `tact_create_registered(name, ...)`;
callbacks mutate core state only through the supplied `tact_host` table.
Returned features are descriptor-defined and queryable through the same
capability APIs.

## Build and install

Build sources, defines, backend options, and feature guards are declared once
in `src/backends.manifest`, consumed by both CMake and Zig.

### CMake (full install metadata)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix /usr/local
```

Backend toggles: `TACTUS_ENABLE_WIN32`, `TACTUS_ENABLE_MACOS`,
`TACTUS_ENABLE_EVDEV`, `TACTUS_ENABLE_X11`, `TACTUS_ENABLE_WAYLAND` (all `ON`
when their platform/library is available). Other options include
`TACTUS_BUILD_TESTS`, `TACTUS_BUILD_FUZZ`, `TACTUS_BUILD_BENCH`, and
`TACTUS_INSTALL_MAN`. Optional dependencies are found automatically: X11/Xi,
libinput ≥ 1.19 + libudev via pkg-config; missing dependencies disable only
that backend. Core needs libc and threads; platform libraries attach only to
backend sources.

Installed consumers use:

```cmake
find_package(tactus CONFIG REQUIRED)
target_link_libraries(app PRIVATE tactus::tactus)
```

or `pkg-config --cflags --libs tactus`. The installed set includes all four
public headers, the library, CMake package config, pkg-config file, and
`tactus(3)`.

### Zig

Zig 0.17.1+ builds the Zig binding module and a static C library from the same
manifest. Options mirror CMake: `-DTACTUS_ENABLE_X11=...`,
`-DTACTUS_ENABLE_WAYLAND=...`, `-DTACTUS_ENABLE_EVDEV=...`,
`-DTACTUS_ENABLE_WIN32=...`, `-DTACTUS_ENABLE_MACOS=...`. `zig build test`
runs the portable C/public-seam and Zig tests and compiles the C examples;
`zig build example` builds the C and Zig examples.
`zig build install` is deliberately limited to the static library, public
headers, and `tactus(3)`; CMake/pkg-config metadata is installed by the CMake
build.

## Minimal C example

```c
#include <inttypes.h>
#include <stdio.h>
#include <tactus.h>

int main(void) {
    char error[256];
    tact *input = tact_create_ex(TACT_BACKEND_AUTO, error, sizeof error);
    if (!input) {
        fprintf(stderr, "tactus: %s\n", error);
        return 1;
    }
    const tact_capabilities *caps = tact_capabilities_get(input);
    if (caps->backend == TACT_BACKEND_NONE) {
        fprintf(stderr, "no input backend: %s\n",
                caps->unavailable_reason ? caps->unavailable_reason
                                         : "unavailable");
        tact_destroy(input);
        return 1;
    }
    if (tact_set_capture(input, 1, 1) != 0) {
        tact_destroy(input);
        return 1;
    }
    tact_event events[64];
    for (;;) {
        size_t n = tact_drain(input, events, 64);
        if (n == 0) break;
        for (size_t i = 0; i < n; ++i) {
            const tact_event *ev = &events[i];
            if (tact_event_is_device_added(ev)) {
                printf("device %u added\n", ev->device_id);
            } else if (ev->role == TACT_ROLE_GAMEPAD_SOUTH) {
                printf("south: %d\n", ev->value);
            } else if (tact_event_is_axis(ev) &&
                       ev->role == TACT_ROLE_GAMEPAD_LEFT_STICK_X) {
                printf("left X: %d\n", ev->value);
            }
        }
    }
    tact_destroy(input);
    return 0;
}
```

### C

```c
#include <inttypes.h>
#include <stdio.h>
#include <tactus.h>

int main(void) {
    char error[256];
    tact *input = tact_create_ex(TACT_BACKEND_AUTO, error, sizeof error);
    if (!input) {
        fprintf(stderr, "tactus: %s\n", error);
        return 1;
    }
    const tact_capabilities *caps = tact_capabilities_get(input);
    if (caps->backend == TACT_BACKEND_NONE) {
        fprintf(stderr, "no input backend: %s\n",
                caps->unavailable_reason ? caps->unavailable_reason
                                         : "unavailable");
        tact_destroy(input);
        return 1;
    }
    if (tact_set_capture(input, 1, 1) != 0) {
        tact_destroy(input);
        return 1;
    }
    tact_device_list *devices = tact_load_devices(input);
    for (uint32_t i = 0; devices && i < devices->count; ++i) {
        const tact_device_info *dev = &devices->items[i];
        printf("device %u: %s (%u controls)\n", dev->id,
               dev->name ? dev->name : "(unnamed)", dev->control_count);
    }
    tact_event events[64];
    for (;;) {
        size_t n = tact_drain(input, events, 64);
        if (n == 0) break;
        for (size_t i = 0; i < n; ++i) {
            const tact_event *ev = &events[i];
            if (tact_event_is_device_added(ev)) {
                printf("device %u added\n", ev->device_id);
            } else if (ev->role == TACT_ROLE_GAMEPAD_SOUTH) {
                printf("south: %d\n", ev->value);
            } else if (tact_event_is_axis(ev) &&
                       ev->role == TACT_ROLE_GAMEPAD_LEFT_STICK_X) {
                printf("left X: %d\n", ev->value);
            }
        }
    }
    tact_unload_devices(devices);
    tact_destroy(input);
    return 0;
}
```

### Zig

```zig
const std = @import("std");
const tactus = @import("tactus");

pub fn main() !void {
    var error_buf: [256]u8 = undefined;
    const input = tactus.createWithError(tactus.backend_auto, &error_buf)
        orelse return error.NoHandle;
    defer tactus.destroy(input);
    const caps = tactus.capabilities(input);
    if (caps.backend == tactus.backend_none) {
        std.debug.print("no backend: {s}\n", .{tactus.cString(caps.unavailable_reason)});
        return;
    }
    _ = try tactus.setCapture(input, true, true);
    var events: [64]tactus.Event = undefined;
    while (tactus.drain(input, &events)) |_| {}
}
```

`examples/generic.c` and `examples/generic.zig` show device snapshots and
event handling; `examples/capture.c` shows a minimal capture-gated loop.
Compile the C examples directly with
`cc -std=c11 examples/generic.c $(pkg-config --cflags --libs tactus)` or via
the installed CMake package.

## Behavior summary

- A handle starts capture-inactive. Live control/axis events are discarded
  until `tact_set_capture(input, focused, captured)` has both flags non-zero.
  Entry flushes stale backend input and, where state-query is supported,
  emits `SYNTHETIC | RESYNC` state. Exit and active device removal synthesize
  neutral values for valid non-neutral buttons, hats, and absolute axes;
  switches are retained, relative axes are untouched, and repeats are no-ops.
- The ring holds 2048 events with 512 slots reserved for critical traffic.
  Ordinary input is accepted only below 1536 occupied slots; drops are counted
  and never overwrite queued data. `tact_drain()`/`tact_drain_timed()` copy
  oldest first without allocation; one consumer thread owns draining.
- Snapshots from `tact_load_devices()` are deeply owned copies valid until
  `tact_unload_devices()` even after handle destruction. Topology events
  indicate when to reload them.
- Timestamps use the shared monotonic `tact_now_ns()` clock. Timed drains
  report source, receipt time, resolution, and enqueue sequence. Native
  kernel timestamps are converted per backend; unavailable/invalid/receipt,
  topology, synthetic, and resync events report receipt time and are not
  globally monotonic across devices. Production order and frame sequence are
  authoritative.
- Output requests (`tact_set_output`, `tact_rumble`,
  `tact_send_output_report`) are asynchronous and best-effort. Accepted
  commands return 0; late backend failures increment output statistics
  (`output_failures`, `last_output_error`). Unsupported features are rejected
  and visible through capabilities.
- Handle creation/destruction is single-owner; capture control is one thread
  and may run alongside one drain consumer; metadata snapshots and
  capability/statistics queries are thread-safe. Do not race teardown.

## Tests and development docs

CMake runs core/fake/capture/ring/fallback tests, an external out-of-tree
backend integration test, fuzz/benchmark smoke harnesses, man coverage and
lint checks, and an installed-consumer smoke test (pkg-config, CMake, C++,
examples). `PLAN.md` is a development roadmap, not installed API
documentation; the headers and `tactus(3)` are normative.

## License

MPL-2.0. See `LICENSE`.
