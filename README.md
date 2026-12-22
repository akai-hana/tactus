<div align="center">

# Tactus
###### Portable raw input acquisition and timestamped, normalized input events for real-time games.

</div>

---

# Contents

- [Introduction](#introduction)
  - [Features](#features)
  - [Threading](#threading)
  - [Conventions](#conventions)
- [Build](#build)
  - [C / CMake](#c--cmake)
  - [Zig](#zig)
- [Usage](#usage)
  - [C](#c)
  - [Zig](#zig)
- [License](#license)

---

# Introduction

Tactus is a small standalone C library for acquiring raw mouse, mouse-button,
wheel, and keyboard input on a dedicated input thread. It isolates the OS raw
input APIs behind one portable API, timestamps every report on a shared
monotonic clock, normalizes native keycodes/buttons to portable codes, and
delivers events through a fixed-capacity lock-free single-producer /
single-consumer ring.

Tactus owns no game policy. Bindings, rebinding, SOCD priority, action
resolution, sensitivity, simulation ticks, snapshots, and cursor capture/warp
stay in the consuming game. The game reports its resulting focus/capture state
to Tactus; Tactus gates gameplay events and synthesizes releases so keys never
stick.

The name follows the same compact humanist vocabulary as Veduta: Latin *tactus*
is the sense of touch (direct physical contact), and the Renaissance *tactus*
was the hand-kept beat that synchronized an ensemble. The library captures
device contact and stamps it against a shared pulse.

## Features

- Dedicated input thread with a blocking OS wait, independent of render/vsync.
- Lock-free SPSC event ring with fixed capacity and drop-oldest overflow
  accounting (`tactus_dropped_count`), with no allocation on the event path.
- Monotonic nanosecond timestamps shared by event stamps and `tactus_now_ns()`.
- Normalized `tactus_key` codes for keyboard keys and mouse buttons; unmapped
  native codes are reported as `TACTUS_KEY_UNKNOWN` rather than aliased.
- Raw relative mouse deltas and wheel deltas with documented units.
- Focus/capture gating: events are emitted only while both focused and
  captured; losing either synthesizes `release` events (flagged
  `TACTUS_EVENT_FLAG_SYNTHETIC`) for every held key/button; entering capture
  flushes stale pending OS events.
- Backends:
  - Linux/X11 XInput2 raw events (`tactus_x11.c`, Xlib + Xi, no elevated
    privileges).
  - Windows Raw Input (`tactus_win32.c`, message-only window + `WM_INPUT`,
    `user32`).
  - Deterministic fake backend (`tactus_fake.c`) for C tests.
  - EVDEV and macOS IOHIDManager are reserved enum values for later backends.
- Portable core plus a thin Zig binding (`tactus` module via `translate-c`).
- No dependency on Zig, Raylib, GLFW, or any engine.

## Threading

| Operation | Thread |
|---|---|
| `tactus_create`, `tactus_destroy` | One owner (startup/shutdown) |
| `tactus_set_capture` | Main/window thread (wakeable) |
| `tactus_drain` | Single consumer (game simulation/input service) |
| `tactus_dropped_count`, `tactus_now_ns` | Any thread |

`tactus_destroy` wakes and joins the input thread; stop the consumer before
destroying the handle. Capabilities returned by `tactus_capabilities_get` are
immutable after `tactus_create` returns.

`TACTUS_BACKEND_AUTO` chooses the first compiled backend that initializes. It
returns a handle even when no backend is available: capabilities then report
`TACTUS_BACKEND_NONE` with a non-NULL `unavailable_reason` so the game can fall
back to its own main-thread input path (for example on Wayland or a headless
session). An invalid or uncompiled explicit backend request returns `NULL`.

## Conventions

- Event timestamps and `tactus_now_ns()` use the same monotonic clock.
- Mouse motion is relative raw device counts: positive dx is right, positive dy
  is down. X11 XInput2 uses `raw_values` device units rounded to nearest
  integer; Win32 emits `RAWMOUSE.lLastX/lLastY` raw counts (absolute/tablet
  reports are not emitted as relative motion).
- Wheel units are 120 per detent (Windows `WHEEL_DELTA`). Positive `value` is
  up/away from the user; positive `value_y` is right. X11 maps buttons 4/5 to
  +120/-120 and 6/7 to +120/-120 horizontal; Win32 emits the raw wheel delta.
- Key/button codes are `tactus_key` values. Keyboard keys are named by their
  unshifted key symbol; mouse buttons use the `TACTUS_KEY_MOUSE_*` codes.
- Events from `tactus_drain` are in timestamp (publication) order. Ring
  overflow drops the oldest buffered events to preserve the newest edges.

---

# Build

## C / CMake

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

On Linux, CMake needs X11 and Xi development libraries. On Windows it links
`user32`. Or compile directly (Linux example):

```sh
cc -std=c11 -O2 -DTACTUS_HAS_X11=1 -Iinclude \
    src/tactus.c src/tactus_fake.c src/tactus_x11.c \
    your_app.c -lX11 -lXi -lpthread
```

Install with CMake:

```sh
cmake --install build --prefix /usr/local
```

## Zig

Run the C and Zig tests, then build the static library and header into
`zig-out/`:

```sh
zig build test
zig build
```

Add Tactus to a Zig project (`build.zig.zon`):

```zig
.dependencies = .{
    .tactus = .{
        .url = "git+https://github.com/akai-hana/tactus#<commit>",
        .hash = "<hash>",
    },
},
```

`zig fetch --save` with that URL fills in the hash.

Then in `build.zig`:

```zig
const tactus_dep = b.dependency("tactus", .{
    .target = target,
    .optimize = optimize,
});
exe.root_module.addImport("tactus", tactus_dep.module("tactus"));
```

The `tactus` module carries the C sources and target-appropriate backend/link
libraries. The public header is also exposed as `@import("tactus").c`.

---

# Usage

## C

```c
#include <tactus.h>

tactus *input = tactus_create(TACTUS_BACKEND_AUTO);
const tactus_capabilities *caps = tactus_capabilities_get(input);
if (caps->backend == TACTUS_BACKEND_NONE) {
    /* fall back to the game's own input path; log caps->unavailable_reason */
}

/* Main/window thread on cursor capture / focus changes. */
tactus_set_capture(input, focused, captured);

/* Consumer thread, once per simulation tick. */
tactus_event events[64];
size_t n = tactus_drain(input, events, 64);
for (size_t i = 0; i < n; ++i) {
    /* events[i].timestamp_ns is comparable with tactus_now_ns() */
}

tactus_destroy(input);
```

## Zig

```zig
const tactus = @import("tactus");

const input = tactus.create(tactus.backend_auto) orelse return error.InputInit;
defer tactus.destroy(input);

const caps = tactus.capabilities(input);
if (caps.backend == tactus.backend_none) {
    // fall back; caps.unavailable_reason is non-null
}

_ = tactus.setCapture(input, true, true);

var events: [64]tactus.Event = undefined;
const n = tactus.drain(input, &events);
```

---

# License

Tactus is licensed under the Mozilla Public License 2.0 (MPL-2.0). See [`LICENSE`](LICENSE).

---

<div align="center">

</> w/ <3 @ [akai_hana](https://github.com/akai-hana)

</div>
