# Tactus

Tactus is a small, app-neutral C library that acquires raw input on a
dedicated thread (or a caller-driven loop) and delivers timestamped, normalized
devices, controls, and events through a bounded lock-free SPSC ring. It is a
transport layer: action bindings, deadzones, calibration, and IME composition
stay in the application.

The complete API contract lives in the installed headers and `tactus(3)`:

- `tactus.h` — core handles, types, events, capture, snapshots, outputs, and
  capability queries.
- `tactus_backend.h` — optional out-of-tree backend ABI and registration.
- `tactus_test.h` — optional deterministic test seam, installed only when
  `TACTUS_ENABLE_TEST_BACKEND=ON`.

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

`tact_open(&config)` creates a handle from `tact_config`
(`tact_config_default()` selects AUTO). AUTO tries current-platform backends
in order — Linux Wayland → X11 XI2 → evdev, Windows Win32, macOS IOHID —
followed by active registered backends in descending `auto_priority`. A failed
start advances to the next candidate and the diagnostic chain is available
from `tact_capabilities_get()`. If all candidates fail, AUTO returns a usable
`TACT_BACKEND_NONE` handle with a reason. Explicit `NONE` also returns a
silent valid handle; an explicit compiled backend that fails initialization,
an unknown registered name, or an uncompiled/invalid selector returns `NULL`.
Set `config.error`/`config.error_capacity` to receive a diagnosis.
`config.preferred`/`config.preferred_count` tries an ordered selector list,
and `config.ring_capacity` selects a power-of-two ring size in
[64, 65536] (default 2048). `config.hooks` optionally supplies paired
`alloc`/`free` callbacks and a monotonic `clock_ns` for core allocations and
receipt/host timestamps; hooks are copied by value, and their user pointer must
outlive the handle and any loaded snapshots. Default handles use a dedicated
input thread. Setting `config.caller_driven = 1` instead starts the backend
synchronously on the opening thread (so start callbacks may run during
`tact_open`) and drives wait/sync/output callbacks from the owner thread via
`tact_wait_event()`. All `timeout_ms` arguments use one convention: negative
waits indefinitely, 0 polls without blocking, and positive bounds the wait.

| Backend | Hotplug | State query | Contacts | Gestures | Text | Output | Frame grouping | Gamepad | Active-layout text | LED | Rumble | Report |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `TACT_BACKEND_EVDEV` | yes | yes | yes | — | — | yes | yes | yes | — | yes | yes | — |
| `TACT_BACKEND_WAYLAND` | yes | — | yes | yes | — | yes | yes | — | — | yes | yes | — |
| `TACT_BACKEND_X11_XI2` | yes | — | yes | — | yes | — | yes | — | yes | — | — | — |
| `TACT_BACKEND_WIN32` | yes | — | yes | — | yes | yes | yes | yes | yes | yes | yes | yes |
| `TACT_BACKEND_MACOS_HID` | yes | — | yes | — | yes | yes | yes | yes | yes | yes | — | yes |
| `TACT_BACKEND_TEST` | yes | yes | yes | yes | yes | yes | yes | yes | yes | yes | yes | yes |

The feature bits are `TACT_FEATURE_*`. `tact_capabilities_get()` reports the
requested/selected backend, selected backend feature flags, compiled feature
union, timestamp defaults, fallback count, and diagnostics.
`tact_device_features_get()` reports per-device contacts/gamepad/output
support from a device snapshot.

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
- **Test** is opt-in at build time (`TACTUS_ENABLE_TEST_BACKEND=ON`; always enabled in
  the non-installed test helper library), explicit-only, never selected by
  AUTO, and exposes a deterministic asynchronous command seam via
  `tactus_test.h`.

The **custom backend** interface lets out-of-tree code add or replace a
backend without editing public enums, core dispatch, or build source lists.
Register a `tact_backend_desc` and `tact_backend_ops` table from
`tactus_backend.h`, then open with `config.backend = TACT_BACKEND_CUSTOM` and
`config.registered_name = name` (or set `TACTUS_ENABLE_CUSTOM_BACKEND=OFF`
to compile out registration). Callbacks mutate core state only through the
supplied `tact_host` table. Returned features are descriptor-defined and
visible through the same capability APIs.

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
`TACTUS_ENABLE_TEST_BACKEND` (default `OFF`), `TACTUS_ENABLE_CUSTOM_BACKEND` (default
`ON`), `TACTUS_BUILD_TESTS`, `TACTUS_BUILD_FUZZ`, `TACTUS_BUILD_BENCH`, and
`TACTUS_INSTALL_MAN`. Optional dependencies are found automatically: X11/Xi,
libinput ≥ 1.19 + libudev via pkg-config; missing dependencies disable only
that backend. Core needs libc and threads; platform libraries attach only to
backend sources.

Installed consumers use:

```cmake
find_package(tactus CONFIG REQUIRED)
target_link_libraries(app PRIVATE tactus::tactus)
```

or `pkg-config --cflags --libs tactus`. The installed set includes
`tactus.h` and `tactus_backend.h` (plus `tactus_test.h` when
`TACTUS_ENABLE_TEST_BACKEND=ON`), the library, CMake package config, pkg-config file,
and `tactus(3)`.

### Zig

Zig 0.17.1+ builds the Zig binding module and a static C library from the same
manifest. Options mirror CMake: `-DTACTUS_ENABLE_X11=...`,
`-DTACTUS_ENABLE_WAYLAND=...`, `-DTACTUS_ENABLE_EVDEV=...`,
`-DTACTUS_ENABLE_WIN32=...`, `-DTACTUS_ENABLE_MACOS=...`,
`-DTACTUS_ENABLE_TEST_BACKEND=...` (default `false`), and
`-DTACTUS_ENABLE_CUSTOM_BACKEND=...` (default `true`). `zig build test`
runs the portable C/public-seam and Zig tests and compiles the C examples;
`zig build example` builds the C and Zig examples.
`zig build install` is deliberately limited to the static library, public
headers, and `tactus(3)`; CMake/pkg-config metadata is installed by the CMake
build.

## Minimal C example

### C

```c
#include <inttypes.h>
#include <stdio.h>
#include <tactus.h>

int main(void) {
    char error[256];
    tact_config config = tact_config_default();
    config.error = error;
    config.error_capacity = sizeof error;
    tact *input = tact_open(&config);
    if (!input) {
        fprintf(stderr, "tactus: %s\n", error);
        return 1;
    }
    const tact_capabilities *caps = tact_capabilities_get(input);
    if (caps->backend == TACT_BACKEND_NONE) {
        fprintf(stderr, "no input backend: %s\n",
                caps->unavailable_reason ? caps->unavailable_reason
                                         : "unavailable");
        tact_close(input);
        return 1;
    }
    if (tact_set_capture(input, 1, 1) != 0) {
        tact_close(input);
        return 1;
    }
    tact_device_list *devices = tact_load_devices(input);
    for (uint32_t i = 0; devices && i < devices->count; ++i) {
        const tact_device_info *dev = &devices->items[i];
        printf("device %u: %s (%u controls)\n", dev->id,
               dev->name ? dev->name : "(unnamed)", dev->control_count);
    }
    tact_event event;
    while (tact_poll_event(input, &event) == 1) {
        if (tact_event_is_device_added(&event)) {
            printf("device %u added\n", event.device_id);
        } else if (event.role == TACT_ROLE_GAMEPAD_SOUTH) {
            printf("south: %d\n", event.value);
        } else if (tact_event_is_axis(&event) &&
                   event.role == TACT_ROLE_GAMEPAD_LEFT_STICK_X) {
            printf("left X: %d\n", event.value);
        }
    }
    tact_unload_devices(devices);
    tact_close(input);
    return 0;
}
```

`examples/generic.c` and `examples/generic.zig` show device snapshots and
event handling; `examples/capture.c` shows a minimal capture-gated loop.
Compile the C examples directly with
`cc -std=c11 examples/generic.c $(pkg-config --cflags --libs tactus)` or via
the installed CMake package.

### Caller-driven loop

For single-threaded applications or an existing event loop, set
`config.caller_driven = 1` and consume events with `tact_wait_event()`. It first
synchronizes capture and processes queued output, returns any already-queued
event without blocking, and otherwise invokes the backend wait callback for
`timeout_ms` before trying again. Do not drain the ring separately before
waiting; one consuming loop is enough:

```c
tact_config config = tact_config_default();
config.caller_driven = 1;
tact *input = tact_open(&config);
if (!input) { /* report config.error as in the previous example */ }

tact_event event;
for (;;) {
    int status = tact_wait_event(input, &event, 16);
    if (status == 1) {
        handle_event(&event);
    } else if (status == 0) {
        /* timeout or wake without an event; keep looping */
    } else {
        break; /* invalid or non-caller-driven handle */
    }
}
tact_close(input);
```

There is no input thread in this mode. Backend start callbacks run on the
owner thread during `tact_open()`, stop callbacks during `tact_close()`, and
wait/sync/output callbacks during `tact_wait_event()`. Calling
`tact_set_capture()` from another thread can wake a blocking call.

### Zig

```zig
const std = @import("std");
const tactus = @import("tactus");

pub fn main() !void {
    var error_buf: [256]u8 = undefined;
    const input = tactus.createWithError(tactus.backend_auto, &error_buf)
        orelse return error.NoHandle;
    defer tactus.close(input);
    const caps = tactus.capabilities(input);
    if (caps.backend == tactus.backend_none) {
        std.debug.print("no backend: {s}\n", .{tactus.cString(caps.unavailable_reason)});
        return;
    }
    _ = tactus.setCapture(input, true, true);
    var events: [64]tactus.Event = undefined;
    while (true) {
        const count = tactus.drain(input, &events);
        if (count == 0) break;
        for (events[0..count]) |event| {
            _ = event;
        }
    }
}
```

## Behavior summary

- A handle starts capture-inactive. Live control/axis events are discarded
  until `tact_set_capture(input, focused, captured)` has both flags non-zero.
  Entry flushes stale backend input and, where state-query is supported,
  emits `SYNTHETIC | RESYNC` state. Exit and active device removal synthesize
  neutral values for valid non-neutral buttons, hats, and absolute axes;
  switches are retained, relative axes are untouched, and repeats are no-ops.
- The ring defaults to 2048 events with 512 slots reserved for critical
  traffic. Ordinary input is accepted only below 1536 occupied slots; drops
  are counted and never overwrite queued data. `tact_drain()` /
  `tact_drain_timed()` copy oldest first without allocation, and
  `tact_poll_event()` pops one event; one consumer thread owns draining.
  `tact_config.ring_capacity` configures a power-of-two size (reserve is one
  quarter, ordinary limit is three quarters).
- Snapshots from `tact_load_devices()` are deeply owned copies valid until
  `tact_unload_devices()` even after handle closure. Topology events indicate
  when to reload them.
- Timestamps use the shared monotonic `tact_now_ns()` clock. Timed drains
  report source, receipt time, resolution, and enqueue sequence. Native kernel
  timestamps are converted per backend; unavailable/invalid/receipt, topology,
  synthetic, and resync events report receipt time and are not globally
  monotonic across devices. Production order and frame sequence are
  authoritative.
- Output requests (`tact_set_output`, `tact_rumble`,
  `tact_send_output_report`) are asynchronous and best-effort. Accepted
  commands enter a fixed 32-entry queue with inline reports up to 64 bytes
  (reports must match the declared nonzero `report_size`); a full queue is
  rejected with -1. Late backend failures increment output statistics
  (`output_failures`, `last_output_error`). Unsupported features are rejected
  and visible through capabilities.
- Handle opening/closing is single-owner; capture control is one thread and
  may run alongside one drain consumer; metadata snapshots and
  capability/statistics queries are thread-safe. Default handles use a
  dedicated input thread; caller-driven handles (`config.caller_driven != 0`)
  run backend start/stop on the owner thread during `tact_open()`/`tact_close()`
  and wait/sync/output callbacks on the owner thread via `tact_wait_event()`.
  Calling `tact_set_capture()` from another thread wakes a blocking
  `tact_wait_event()`. Do not race teardown.

## Tests and development

CMake runs core/test/capture/ring/fallback tests, an external out-of-tree
backend integration test, fuzz/benchmark smoke harnesses, man coverage and
lint checks, and an installed-consumer smoke test (pkg-config, CMake, C++,
examples). The headers and `tactus(3)` are normative API documentation.

## License

MPL-2.0. See `LICENSE`.
