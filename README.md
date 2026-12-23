<div align="center">

# Tactus

###### Mouse & keyboard raw input for real-time applications.

<img alt="Tactus reading X11/XInput2 raw mouse motion at about 950 Hz while a raylib 3D demo renders at 30 fps" src="https://github.com/user-attachments/assets/9b770083-7693-4aa1-b2ee-8e07cf4c3fde" />

</div>

Tactus is a small C library that reads mouse and keyboard input on its own thread, so the application's frame rate doesn't limit how often input is read.

Even when e.g. a game is rendered at 30 fps, Tactus will read a 1000 Hz mouse at 1000 Hz. Tactus timestamps each input event on arrival and queues it until the application collects it. To act on input faster than the frame rate, call `tactus_drain` from a loop that runs independently of rendering.

Tactus is completely multi-platform, including backends to support Windows (Raw Input), Linux/X11 (XInput2 2.1), Linux/Wayland (libinput + xkbcommon), Linux evdev, and macOS (IOHIDManager), sharing the same C API across all platforms, and an optional thin Zig binding for ergonomy if used on a Zig codebase.

Its dependencies are `user32` on Windows; `IOKit`/`CoreFoundation`/`Carbon` system frameworks on macOS; `Xlib`/`Xi` for X11; `libinput`/`libudev`/`xkbcommon` for Wayland; and Linux input headers plus `pthreads` for evdev. When no backend is available or initialization fails, `tactus_create` still returns a handle that reports `TACTUS_BACKEND_NONE` so the application can use its own input path.

> [!NOTE]
> Tactus hasn't been extensively tested on platforms other than Linux. \
> I've tried my best through virtualization, but I might've missed something. \
> Testers, issues and PRs for the Windows/MacOS platforms are very welcome.
>
> PRs to add bindings to other languages are also appreciated.

## Contents

- [Features](#features)
- [Known issues](#known-issues)
- [Build](#build)
- [Usage](#usage)
- [Behavior](#behavior)
- [Contributing](#contributing)
- [License](#license)

## Features
 
- Dedicated input thread that sleeps until the OS delivers input.
- Lock-free single-producer/single-consumer (SPSC) event ring holding 2048 events; `tactus_drain` never allocates.
- A monotonic nanosecond timestamp on every event.
- One set of key and mouse button codes for all OSes and platforms.
- Raw relative mouse motion and wheel deltas.
- When your application loses focus or cursor capture, Tactus stops emitting input and sends release events for held keys and buttons.
- CMake package config (`find_package(tactus CONFIG)`) and pkg-config metadata for easy integration.
 
Tactus only delivers input. Interpreting and acting on it is up to your application.
 
## Known issues

**Windows**
 
- Only one window per process can receive raw input from a given device class. Tactus therefore conflicts with any engine or library in the same process that also registers for raw mouse or keyboard input.

**Linux (X11)**
 
- Keys whose active-layout symbol has no matching `tactus_key` report `TACTUS_KEY_UNKNOWN`. This includes letters on a Cyrillic layout and most unshifted AZERTY number-row symbols. See [Key codes](#key-codes).
- The X11 backend requires XInput2 2.1 at runtime; older X servers fail to initialize and report `TACTUS_BACKEND_NONE`.

**Linux (Wayland)**

- Wayland has no protocol for global raw device input; clients only receive input while one of their own surfaces has focus. The Wayland backend therefore reads the Linux input stack through libinput (the same device layer Wayland compositors use), so it needs permission to open `/dev/input/event*` devices (for example the active session's logind/uaccess ACL or the `input` group). Without that access it fails to initialize and reports `TACTUS_BACKEND_NONE`.
- The Wayland backend requires libinput 1.19+ and maps keys with xkbcommon's default keymap (respecting `XKB_DEFAULT_*` environment variables). A compositor layout configured only inside the compositor may not match that keymap.
- Touchpad gestures and finger-scroll events are not mapped; the backend covers mice, keyboards, and wheel events.
- `TACTUS_BACKEND_AUTO` prefers Wayland when `WAYLAND_DISPLAY` is set, including in XWayland sessions, so native Wayland windows receive input.

**Linux (evdev)**

- The evdev backend reads `/dev/input/event*` directly and requires read permission (root, the `input` group, or logind/uaccess). It does not grab devices, so the desktop and other applications continue to receive input too.
- Key codes come from Linux evdev codes and follow physical/US-named positions rather than the active keyboard layout. Mouse devices with high-resolution wheels report v120 units; legacy wheels report 120 units per detent.

**macOS**

- Reading raw input through IOHIDManager requires Input Monitoring permission in System Settings → Privacy & Security → Input Monitoring. Without it `tactus_create` still returns a handle, but its backend is `TACTUS_BACKEND_NONE` with an explanatory `unavailable_reason`.
- The macOS backend matches IOHID mouse, pointer, keyboard, and keypad devices. Trackpad gestures and device types that macOS exposes only through higher-level event APIs are not included.
- Keys are mapped through the active keyboard layout using `TISInputSource`/`UCKeyTranslate`; wheel steps are reported as 120 units per detent.

## Build
 
Requires CMake 3.16+ or Zig 0.17.1+. Tested with Zig 0.17.1 and CMake 4.5.1.

On Linux, the evdev backend needs only the kernel input headers and pthreads. CMake enables the X11 backend when Xlib/Xi development files are found and the Wayland backend when libinput (>= 1.19), libudev, and xkbcommon are found; missing optional libraries simply disable that backend. On Debian/Ubuntu the development packages are `libx11-dev libxi-dev libinput-dev libudev-dev libxkbcommon-dev`. On macOS no third-party libraries are needed: the backend uses the `IOKit`, `CoreFoundation`, and `Carbon` system frameworks.
 
### CMake
 
```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```
 
To use Tactus from another CMake project:
 
```cmake
add_subdirectory(tactus)
target_link_libraries(your_app PRIVATE tactus::tactus)
```
 
Tests are built only when Tactus is the top-level project; set `TACTUS_BUILD_TESTS` to override.

To install the static library, header, CMake package config, and pkg-config file:
 
```sh
cmake --install build --prefix /usr/local
```
 
Consumers can then use either CMake:

```cmake
find_package(tactus CONFIG REQUIRED)
target_link_libraries(your_app PRIVATE tactus::tactus)
```

or pkg-config:

```sh
cc app.c $(pkg-config --cflags --libs tactus)
```
 
### Direct compilation (Linux)
 
```sh
# X11 backend
cc -std=c11 -O2 -DTACTUS_HAS_X11=1 -Iinclude \
    src/tactus.c src/tactus_fake.c src/tactus_x11.c \
    your_app.c -lX11 -lXi -lpthread

# evdev backend (no extra libraries)
cc -std=c11 -O2 -DTACTUS_HAS_EVDEV=1 -Iinclude \
    src/tactus.c src/tactus_fake.c src/tactus_evdev.c \
    your_app.c -lpthread

# Wayland backend
cc -std=c11 -O2 -DTACTUS_HAS_WAYLAND=1 -Iinclude \
    src/tactus.c src/tactus_fake.c src/tactus_wayland.c \
    your_app.c -linput -ludev -lxkbcommon -lpthread
```

On macOS, compile `src/tactus.c`, `src/tactus_fake.c`, and `src/tactus_macos.c`
with `-DTACTUS_HAS_MACOS=1` and link
`-framework IOKit -framework CoreFoundation -framework Carbon`.
 
### Zig
 
To run the C and Zig tests, then build the static library and header into `zig-out/`:
 
```sh
zig build test
zig build
```
 
To add Tactus to a Zig project, declare it in `build.zig.zon`:
 
```zig
.dependencies = .{
    .tactus = .{
        .url = "git+https://github.com/akai-hana/tactus#<commit>",
        .hash = "<hash>",
    },
},
```
 
Running `zig fetch --save` with that URL fills in the hash. Then import the module in `build.zig`:
 
```zig
const tactus_dep = b.dependency("tactus", .{
    .target = target,
    .optimize = optimize,
});
exe.root_module.addImport("tactus", tactus_dep.module("tactus"));
```
 
The module includes the C sources and the backend and libraries for the target. On Linux the Zig build links X11/Xi, libinput, libudev, xkbcommon, and pthread; on macOS it links IOKit, CoreFoundation, and Carbon. The C header is exposed as `@import("tactus").c`; the binding also exposes `tactus.key_*` constants, `keyName`, event helpers, backend constants (including `backend_wayland`), and version constants.
 
## Usage
 
No events are emitted until you call `tactus_set_capture` with both `focused` and `captured` set.
 
### C
 
```c
#include <stdbool.h>
#include <tactus.h>
 
tactus *input = tactus_create(TACTUS_BACKEND_AUTO);
if (!input) {
    /* Allocation failed. */
}
const tactus_capabilities *caps = tactus_capabilities_get(input);
if (caps && caps->backend == TACTUS_BACKEND_NONE) {
    /* Use your own input path and log caps->unavailable_reason. */
}
 
/* Check TACTUS_VERSION_STRING for logging or compatibility checks. */

/* Main/window thread: call on focus or cursor-capture changes. */
tactus_set_capture(input, focused, captured);
 
/* Consumer thread: empty the ring once per simulation tick. */
tactus_event events[64];
size_t n;
while ((n = tactus_drain(input, events, 64)) > 0) {
    for (size_t i = 0; i < n; ++i) {
        const tactus_event *e = &events[i];
        if (e->type == TACTUS_EVENT_KEY && e->code == TACTUS_KEY_W) {
            bool down = tactus_event_is_down(e);
            (void)down;
            /* ... */
        }
    }
}
 
/* Shutdown: stop the consumer first. */
tactus_destroy(input);
```
 
### Zig
 
```zig
const tactus = @import("tactus");
 
const input = tactus.create(tactus.backend_auto) orelse return error.InputInit;
defer tactus.destroy(input);
 
const caps = tactus.capabilities(input);
if (caps.backend == tactus.backend_none) {
    // Fall back; caps.unavailable_reason is non-null.
}
 
_ = tactus.setCapture(input, true, true);
 
var events: [64]tactus.Event = undefined;
while (true) {
    const n = tactus.drain(input, &events);
    if (n == 0) break;
    for (events[0..n]) |*e| {
        if (e.type == tactus.event_key and e.code == tactus.key_w) {
            const down = tactus.eventIsDown(e);
            _ = down;
        }
    }
}
```
 
## Behavior
 
### Events
 
```c
typedef struct tactus_event {
    uint64_t timestamp_ns; /* same clock as tactus_now_ns() */
    uint32_t type;         /* tactus_event_type */
    uint32_t code;         /* tactus_key, or 0 for motion and wheel */
    int32_t  value;
    int32_t  value_y;
    uint32_t flags;        /* TACTUS_EVENT_FLAG_* */
} tactus_event;
```
 
| `type` (`TACTUS_EVENT_*`) | `value` | `value_y` |
|---|---|---|
| `KEY`, `MOUSE_BUTTON` | 1 = down, 0 = up | 0 |
| `MOUSE_MOTION` | `dx`, positive is right | `dy`, positive is down |
| `WHEEL` | vertical, positive is up (away from you) | horizontal, positive is right |
 
`value` and `value_y` are the public header's field names: `value` is the primary value (key/button state, mouse `dx`, or vertical wheel delta), and `value_y` is the second axis (mouse `dy` or horizontal wheel delta). Use `tactus_event_is_down`, `tactus_event_is_up`, and `tactus_event_is_synthetic` (or the Zig `eventIsDown`/`eventIsUp`/`eventIsSynthetic` wrappers) instead of open-coding those checks.
 
- **Time:** `timestamp_ns` records when Tactus read the event, not when the device sent it.
- **Order:** `tactus_drain` returns events oldest first.
- **Overflow:** a full ring drops its oldest events, and `tactus_dropped_count` counts them. A dropped press or release can leave your key state wrong.
- **Mouse motion:** unaccelerated raw device counts. On X11, Tactus reads XInput2 raw values, rounds each value to the nearest integer, and ignores absolute valuators; on Windows and macOS, it ignores absolute position reports; on Wayland it uses libinput's unaccelerated deltas rounded to integers; on evdev it uses the kernel's relative `REL_X`/`REL_Y` values.
- **Wheel:** one detent is 120 units (Windows `WHEEL_DELTA`). On X11, Tactus reports whole detents only and maps buttons 4/5 to +120/-120 vertical and 6/7 to -120/+120 horizontal. On Windows, it passes the device's delta through, which can be smaller than one detent. On Wayland and evdev, high-resolution/v120 deltas are passed through in 120-unit detent units; on macOS, HID wheel steps are scaled to 120 units per step.
 
### Key codes
 
Key codes are named after US keys but follow the keyboard layout, not the physical key position. On Windows, X11, and macOS, Tactus maps keys through the active keyboard layout (on X11, the active XKB group; on macOS, `TISInputSource`/`UCKeyTranslate`). Wayland maps keys through xkbcommon's default keymap, while evdev maps Linux key codes directly and is therefore layout independent (physical/US-named positions). On a French AZERTY layout, for example, the key where QWERTY has `Q` reports `TACTUS_KEY_A`, and the physical `W` position reports `TACTUS_KEY_Z`. Physical WASD therefore does not report `TACTUS_KEY_W`/`A`/`S`/`D` on AZERTY.

Keys without a matching `tactus_key` report `TACTUS_KEY_UNKNOWN`. This includes layout symbols such as Cyrillic letters and most unshifted AZERTY number-row symbols. Mouse buttons use `TACTUS_KEY_MOUSE_*`. Keypad keys report `TACTUS_KEY_KP_*` regardless of Num Lock, and keypad Enter reports `TACTUS_KEY_KP_ENTER`. `tactus_key_name` returns a stable uppercase name (`"W"`, `"F1"`, `"KP_ENTER"`, `"MOUSE_LEFT"`) for logging or configuration UI, and `"UNKNOWN"` for unknown or reserved codes. The Zig binding exposes key constants as `tactus.key_w`, `tactus.key_f1`, etc., plus `keyName`.
 
### Focus and capture
 
Tactus does not grab or move the cursor; `tactus_set_capture` only tells it whether to emit events. When your application loses focus or capture, the input thread emits a release event, flagged `TACTUS_EVENT_FLAG_SYNTHETIC`, for every held key and button that has a known code. When your application has both again, stale OS events are discarded. When the focus/capture state changes, `tactus_set_capture` wakes the input thread so these transitions happen promptly; calling it with the current state is a no-op.
 
### Backends
 
| Backend | Implementation |
|---|---|
| Linux/X11 (`tactus_x11.c`) | XInput2 2.1 raw events via Xlib and Xi; no elevated privileges |
| Linux/Wayland (`tactus_wayland.c`) | libinput udev devices + xkbcommon keymap; requires `/dev/input` access |
| Linux/evdev (`tactus_evdev.c`) | Direct `/dev/input/event*` polling with inotify hotplug; no extra libraries beyond pthreads |
| Windows (`tactus_win32.c`) | Raw Input via a message-only window and `WM_INPUT` |
| macOS (`tactus_macos.c`) | IOHIDManager device callbacks on a CFRunLoop; requires Input Monitoring permission |
| Fake (`tactus_fake.c`) | Deterministic backend for Tactus's own tests |

`TACTUS_BACKEND_AUTO` never selects the fake backend. On Windows it selects Win32, on macOS it selects IOHIDManager, and on Linux/Unix it selects Wayland when `WAYLAND_DISPLAY` is set, otherwise X11 when `DISPLAY` is set, otherwise evdev (falling back to any compiled backend). If there is no backend for the target, or it fails to initialize, `tactus_create` still returns a handle: its capabilities report `TACTUS_BACKEND_NONE` and a non-NULL `unavailable_reason`. An explicitly requested backend that fails to initialize behaves the same way.

`tactus_create` returns `NULL` for an invalid or uncompiled backend, or if allocation fails. The explicit backends are X11, Wayland, evdev, Win32, macOS HID, and the test-only fake backend.
 
### Threading
 
| Operation | Thread |
|---|---|
| `tactus_create`, `tactus_destroy` | A single owner, at startup and shutdown |
| `tactus_set_capture` | One thread, usually the main/window thread; wakes the input thread when the state changes |
| `tactus_drain` | A single consumer (such as a simulation loop or input service) |
| `tactus_capabilities_get`, `tactus_dropped_count`, `tactus_now_ns` | Any thread |
 
`tactus_destroy` wakes and joins the input thread. Stop the consumer before calling it. A handle's capabilities do not change after `tactus_create` returns.
 
## Contributing
 
Pull requests are welcome, including bug fixes, bindings for other languages, or improvements of any kind.
 
## Motivations

This library was developed as part of a videogame I'm developing in [raylib](https://www.raylib.com/).

On a quest to achieve the lowest possible input delays and latency, I settled on the idea to multi-thread, and to separate the input thread from the main game rendering thread, similar to what [osu!lazer](https://github.com/ppy/osu-framework/wiki/Threading) does.
 
## License
 
[Mozilla Public License 2.0](LICENSE) (MPL-2.0).
 
---
 
<div align="center">
 
</> w/ <3 @ [akai_hana](https://github.com/akai-hana)
 
</div>
