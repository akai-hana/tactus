<div align="center">

# Tactus

###### Portable raw input devices for real-time applications.

<img alt="Tactus delivering timestamped generic raw input events from devices on a dedicated thread while an application renders" src="https://github.com/user-attachments/assets/9b770083-7693-4aa1-b2ee-8e07cf4c3fde" />

</div>

## Overview

Tactus is a small, cross-platform C library that reads raw input devices on its own thread, so the application's frame rate doesn't limit input capture. It delivers one generic stream of devices, controls, and timestamped events instead of a mouse-and-keyboard-specific API.

Input events are read and timestamped as the OS delivers them, keeping acquisition independent of the main application's rendering rate. Mouse, keyboard, gamepad, joystick, wheel, tablet, media, and switch controls all use the same model where the selected backend exposes them.

Backends cover Windows (Raw Input), Linux/X11 (XInput2 2.1), Linux/Wayland (libinput + udev), Linux evdev, and macOS (IOHIDManager), with a deterministic fake backend for tests. Thin Zig bindings are also available. Current per-backend coverage and limitations are listed under [Known issues](#known-issues).

Tactus is a raw transport layer. Binding controls to actions, applying deadzones or calibration, and full text/IME composition remain the application's job. Tactus 1.0 added normalized contacts, gestures, optional active-layout text, asynchronous device outputs, and a compact gamepad label helper. Tactus 1.1 adds native timestamp provenance where backends expose it, timed event draining, ring and timestamp telemetry, and ordered backend fallback.

When no backend is available or backend initialization fails, `tact_create` returns a handle whose capabilities report `TACT_BACKEND_NONE` and a non-NULL `unavailable_reason`, so the application can fall back to its own input path.

> [!NOTE]
> Tactus hasn't been extensively tested on platforms other than Linux. \
> CI compiles the Windows and macOS builds and runs the portable core and
> mapping tests, but their hardware backends are not yet hardware-verified.
> Real 8 kHz mouse/keyboard hardware latency and drop-rate testing is also
> still pending. Testers, issues, and PRs for Windows, macOS, and 8 kHz input
> hardware are very welcome.
>
> PRs for bindings to other languages are also appreciated.

## Contents

- [Overview](#overview)
- [Devices, controls, and events](#devices-controls-and-events)
- [Features](#features)
- [Known issues](#known-issues)
- [Build](#build)
- [Usage](#usage)
- [Generic input API](#generic-input-api)
- [Behavior](#behavior)
- [Contributing](#contributing)
- [Versioning, ABI, and security](#versioning-abi-and-security)
- [Motivations](#motivations)
- [License](#license)

## Devices, controls, and events

Tactus has three core concepts:

- **Device**: one logical input device as the backend exposes it. It is not necessarily one physical product: composite or OS devices may appear separately, and virtual devices are included. Each connected device has a session-scoped `device_id`, a name, class hints, optional vendor/product/bus identifiers, a list of controls, a contact limit, and optional writable outputs. Devices appear and disappear through snapshots and hotplug events.
- **Control**: one addressable input on a device, such as a keyboard key, pointer button or axis, gamepad button, hat, switch, media key, or relative/absolute axis. Its `control_id` is device-local and opaque. Metadata describes its kind, value range and neutral value, whether it is relative or absolute, and portable aliases such as a semantic `role`, optional HID usage, or backend-native identifiers.
- **Event**: a timestamped observation referring to a device and, for controls, a control. `TACT_EVENT_CONTROL` carries discrete state; `TACT_EVENT_AXIS` carries one scalar axis value or delta; `TACT_EVENT_CONTACT` carries normalized touch/pen lifecycle data; `TACT_EVENT_GESTURE` carries recognized gesture phases; `TACT_EVENT_TEXT` carries one Unicode scalar from optional layout translation. Events produced from one OS report share a timestamp and a per-device `frame` so simultaneous inputs can be grouped. `TACT_EVENT_FLAG_SYNTHETIC` and `TACT_EVENT_FLAG_RESYNC` mark state that was not read directly from a fresh report.

```text
DEVICE (device_id) ──> CONTROL (control_id, kind, metadata/aliases)
                            ▲
EVENT { device_id, control_id, value, timestamp_ns, frame, flags }
```

A gamepad is a device with button, hat, and stick-axis controls. Pressing a gamepad button produces a control event for that device and control; moving a stick produces axis events for its axes. A keyboard key is a button control on a keyboard device, and a mouse button is a button control on a pointer device. Mouse motion and wheel movement are relative axis events. All of them use the same event structure and drain path.

Controls are the source of truth; device class flags are hints for filtering or UI. Device and control IDs are scoped to one handle/session and do not identify the same product in another run. On the simple path, compare an event's `role` directly with `TACT_ROLE_*` constants. Load device metadata only when you need custom/arbitrary controls, value ranges, names, or a hotplug inventory.

The public contract is defined by `include/tactus.h` and `tact(3)`.

## Features

- Dedicated input thread that sleeps until the OS delivers input or capture state changes.
- One unified generic model: devices, controls, scalar axis events, and per-device frame grouping.
- Device discovery, hotplug where the backend supports it, and owned device/control snapshots.
- Timestamped, normalized events through a lock-free single-producer/single-consumer (SPSC) ring holding 2048 events, with 512 slots reserved for topology, synthetic, and resync traffic. `tact_drain` never allocates.
- A monotonic nanosecond timestamp on every event, shared with `tact_now_ns`: the best available native kernel/OS event time where a backend supplies it, with truthful userspace receipt fallback and provenance through `tact_drain_timed`.
- Telemetry for ring occupancy, high-water mark, drop classification, accepted timestamps by source, and backend selection/fallback diagnostics.
- Focus/capture gating: live control/axis input stops while inactive, and held/non-neutral controls are synthetically neutralized when capture is lost.
- Fixed-point absolute-axis, contact, and gesture normalization to a documented full scale, with relative axes preserving raw deltas and wheel v120 units.
- Physical keyboard identity that does not depend on the active keyboard layout, plus optional Unicode text events with platform dead-key translation where supported.
- Normalized touch/pen contacts with begin/update/end/cancel lifecycle and synthetic cancellation on capture loss or removal.
- Native gesture events where the platform provides them.
- Asynchronous best-effort device outputs (LEDs, rumble/force feedback, feature/output reports) advertised through device metadata.
- A compact gamepad button label helper covering generic, Xbox, PlayStation, and Nintendo layouts while preserving arbitrary/vendor controls through kind, native identifiers, HID usage aliases where available, and metadata.
- CMake package config (`find_package(tactus CONFIG)`) and pkg-config metadata for easy integration.
- Thin Zig bindings with C-header access and typed constants/wrappers.
- Deterministic fake backend for core tests.

Tactus only transports input. Interpreting and acting on it is up to your application.

## Known issues

The exact current coverage differs by backend. All backends share the same generic model, but not every backend exposes every device class or capability yet.

**Windows**

- Standard Raw Input mouse and keyboard reports are exposed as two aggregate devices (`Windows Raw Mouse` and `Windows Raw Keyboard`). In addition, readable Raw Input HID collections with registered top-level usages (Generic Desktop joystick, gamepad, keypad, multi-axis, and system control; Consumer Control; generic, pen, touch screen, and touch pad Digitizer) are parsed through the Windows HID parser (`HidP_*`) and exposed per collection path, including buttons, hats, axes, consumer controls, and report IDs. HID capabilities, controls, groups, and usages have bounded fixed limits; unreadable or unparseable collections, and descriptors exceeding those limits, are rejected cleanly rather than partially registered. Device changes trigger a rescan. The backend advertises `TACT_CAP_HOTPLUG | TACT_CAP_CONTACTS | TACT_CAP_TEXT | TACT_CAP_OUTPUT`, with no state query, gestures, or synthetic capture-entry resynchronization.
- Raw Input allows only one window per process to receive a given raw input device class. Tactus therefore conflicts with any engine or library in the same process that also registers for raw mouse or keyboard input.
- Absolute mouse reports are ignored; only relative mouse motion is used. Standard raw wheel deltas are passed through as reported and can be smaller than one 120-unit detent. HID stateful values are emitted only when they change because Raw Input cannot query current state; relative HID values emit only when nonzero. After capture-entry flush, the first HID report establishes zero baselines without emitting a burst of zero events for absent controls, while non-neutral controls present in that report still emit immediately. Flush also drains queued thread messages, consuming and discarding stale `WM_INPUT` reports while still dispatching device-change notifications.
- Keyboard controls use physical VKey/scan-code identity. `VK_OEM_102` (scan code `0x56`, the ISO extra key) folds to the `BACKSLASH` role; the HID keyboard page aliases both usage `0x31` and usage `0x64` to `BACKSLASH`, and non-US `#` usage `0x32` has no role. Standard raw keyboard presses also produce `TACT_EVENT_TEXT` through the active Windows layout (`ToUnicodeEx`, including dead-key state); full IME candidate/composition remains with the focused application.
- Raw HID digitizer collections with tip/in-range and contact-ID elements produce normalized contact events. Writable HID LED and output/feature report elements are exposed as device outputs. An optional XInput adapter loaded dynamically (`xinput1_4`, `xinput1_3`, or `xinput9_1_0`) and an optional WinRT `Windows.Gaming.Input.Gamepad` adapter loaded through `combase` expose controllers as gamepad devices with sticks, triggers, buttons, and duration-limited rumble (WinRT exposes the 14 standard buttons plus four paddles; left/right motors are mapped). Native gesture recognition and arbitrary vendor protocols are not covered.

**Linux (X11)**

- The X11 backend requires XInput2 2.1 at runtime. Older servers fail to initialize and report `TACT_BACKEND_NONE` with a reason.
- Enabled XI2 slave pointer, slave keyboard, and floating slave devices are enumerated dynamically. Raw pointer motion and buttons, physical keyboard keys, relative valuators, scroll-class valuators, buttons 4–7, and absolute valuators are mapped to generic controls; absolute valuators are normalized. Hierarchy and device-change events trigger rescans and removal/addition. The backend advertises `TACT_CAP_HOTPLUG | TACT_CAP_CONTACTS | TACT_CAP_TEXT`; it does not support state queries, gestures, or device outputs.
- Events are attributed only when their source/device ID exactly matches a registered device; events from unknown IDs are ignored rather than guessed onto another device. Raw motion frames size their entry storage from the valuator mask. Startup registration is transactional and publishes no topology events if initialization fails, while runtime rescan failures skip devices that fail registration without tearing down working devices.
- When a device has no scroll-class valuator, buttons 4–7 produce wheel deltas in 120-unit detents (4/5 vertical around zero, 6/7 horizontal); pointer buttons 1/2/3/8/9 map to the five pointer button roles and other buttons stay generic/unmapped. Scroll-class valuators are scaled from their X server increment to 120 units per detent. Raw delivery is still server and driver dependent and X11 cannot offer sub-button wheel precision beyond its valuator data.
- When the server supports XI2 2.2, touch events are normalized into finger contact lifecycles; older servers fall back to XI2 2.1 without touch events. Keyboard roles come from physical keycode positions (Linux keycode + 8); translated `TACT_EVENT_TEXT` events are additionally produced on key presses through XIM/XLookupString using the active XKB layout, including dead-key composition where the input method supports it. Full IME composition remains with the focused application; gestures are not modeled.

**Linux (Wayland)**

- Wayland has no protocol for global raw device input; clients only receive input while one of their own surfaces has focus. The Wayland backend reads the Linux input stack through libinput/udev, so it needs permission to open `/dev/input/event*` devices (for example the active session's logind/uaccess ACL or the `input` group). If no readable pointer/keyboard devices are available on the seat, startup fails and reports `TACT_BACKEND_NONE` with a reason.
- The backend requires libinput 1.19+ and libudev; device bus metadata is populated when built against libinput 1.26+ and otherwise left zero. Its capability flags are `TACT_CAP_HOTPLUG | TACT_CAP_CONTACTS | TACT_CAP_GESTURES | TACT_CAP_OUTPUT`; it does not provide state-query resync.
- Current coverage includes relative unaccelerated pointer motion, five pointer buttons, wheel v120 scrolling, continuous/finger scroll axes in continuous relative units (without inventing detents), physical keyboard keys, lid, tablet-mode, and keypad-slide switches (keypad-slide has no semantic role), tablet tool axes/proximity/tip/buttons/tool types and pen/eraser contacts, tablet-pad buttons/rings/strips, touch and tablet contact lifecycles, touchpad swipe/pinch/hold gesture phases, keyboard LED outputs, force-feedback rumble, and device add/remove. Gamepads and joysticks are not mapped; unsupported libinput devices or events are skipped.
- Relative axis emission includes only axes whose delta is nonzero; zero-delta companion axes are not emitted. The device list grows dynamically rather than imposing a fixed device-count cap. Initial queued topology and switch events are processed during startup, and remaining queued libinput events are discarded when a wake/stop interrupts dispatch so they cannot stall the next wait.
- Keyboard roles are physical Linux key codes and are not translated through the active layout; `TACT_CAP_TEXT` is not advertised.

**Linux (evdev)**

- The evdev backend reads `/dev/input/event*` directly and requires permission to open the devices (root, the `input` group, or logind/uaccess ACLs). Without access to `/dev/input` or if inotify cannot be initialized, startup fails and reports `TACT_BACKEND_NONE`; individual devices that cannot be opened or queried are skipped.
- It does not grab devices, so the desktop and other applications continue to receive input. Devices are kernel input nodes, not a guaranteed one-device-per-physical-product grouping, and virtual devices are included.
- This is currently the broadest generic backend: it covers keyboard/media/pointer/gamepad/joystick/tablet/generic buttons, relative pointer and wheel axes (including high-resolution v120 wheels), normalized absolute axes, paired hat axes, persistent switches, hotplug, and state queries.
- Protocol-B multi-touch slots become normalized contact lifecycles; aggregate `ABS_MT_*` axes and touch/tool pseudo-buttons are consumed into contacts rather than exposed as ordinary controls. Keyboard LED and force-feedback rumble outputs are exposed as device outputs (`TACT_CAP_OUTPUT`); generic feature/output report writes and gesture recognition are not provided, so `TACT_CAP_GESTURES` and `TACT_CAP_TEXT` are not advertised.
- Keys use physical Linux evdev codes and are layout independent. Auto-repeat events from the kernel (`EV_KEY` value 2) are ignored. `SYN_DROPPED` triggers a state resync from the kernel where the required ioctls work.
- Key roles are US/physical key positions by name (for example `TACT_ROLE_KEY_W` is the physical W position even on a different layout). Text and IME interpretation remain outside this backend.

**macOS**

- Reading raw input through IOHIDManager requires Input Monitoring permission in System Settings → Privacy & Security → Input Monitoring. Without it, backend initialization fails and the handle reports `TACT_BACKEND_NONE` with an explanatory `unavailable_reason`.
- The backend matches Generic Desktop pointer, mouse, keyboard, keypad, joystick, gamepad, multi-axis, and system-control devices, Consumer Control devices, and generic, pen, touch screen, or touch pad Digitizer devices. Per-device HID elements are exposed as generic buttons, hats, and relative or normalized absolute axes; non-relative controls are seeded from their current initial value, element lookups are indexed instead of linear per event, and match/removal callbacks provide hotplug. Capture-entry flush discards queued stale callbacks without replacing the baseline state. Its capability flags are `TACT_CAP_HOTPLUG | TACT_CAP_CONTACTS | TACT_CAP_TEXT | TACT_CAP_OUTPUT`; it does not support state queries or gestures.
- HID wheel and consumer AC Pan values are scaled by 120; relative pointer axes are preserved, while absolute elements are normalized. Digitizer collections with contact/tip/range signals produce normalized finger and pen contact lifecycles with pressure and tilt. Writable HID LED elements and output/feature report elements are exposed as device outputs. Gesture events and haptic/rumble outputs are not provided.
- Keyboard controls use physical USB HID keyboard usages (usage `0x64` aliases `BACKSLASH`; non-US `#` usage `0x32` has no role). Key presses also produce translated `TACT_EVENT_TEXT` through Carbon `TIS`/`UCKeyTranslate` using the active layout and dead-key state; full IME composition remains with the focused application.
- Devices available only through GameController (`GCController`) are exposed by a dynamic Objective-C runtime adapter as ordinary gamepad devices with buttons, sticks, and triggers. GameController haptics are not exposed as rumble, and AppKit-only devices are not covered.

**Cross-platform notes**

- Backends advertise only capabilities they implement: `TACT_CAP_CONTACTS` on evdev, Wayland, X11, Win32, macOS, and fake; `TACT_CAP_GESTURES` on Wayland and fake; `TACT_CAP_TEXT` on X11, Win32, macOS, and fake; `TACT_CAP_OUTPUT` on evdev, Wayland, Win32, macOS, and fake. See the backend descriptions above for each backend's contract.
- `tact_gamepad_button_label` is a headless label helper independent of backend coverage; all semantic roles remain available even where a platform has no label mapping or no backend emits that role.
- Not every defined semantic role is emitted by every backend; check the backend coverage descriptions above.

## Build

Requires CMake 3.16+ or Zig 0.17.1+. Tested with Zig 0.17.1 and CMake 4.5.1.

Platform dependencies are:

- **Windows:** `user32` and `hid` (Raw Input and HID parser); XInput and WinRT Gaming Input are loaded dynamically when available.
- **macOS:** `IOKit`, `CoreFoundation`, `Carbon`, `CoreServices`, `Foundation`, `GameController`, and `objc` system libraries.
- **Linux:** pthreads; optional X11 backend uses `Xlib`/`Xi`; optional Wayland backend uses `libinput` 1.19+ and `libudev`; evdev needs only Linux input headers and pthreads.

On Linux, CMake enables the X11 backend when Xlib/Xi development files are found, and the Wayland backend when libinput (>= 1.19) and libudev are found through pkg-config. Missing optional libraries simply disable that backend. On Debian/Ubuntu the development packages are `libx11-dev libxi-dev libinput-dev libudev-dev`.

### CMake

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Tests are built only when Tactus is the top-level project; set `TACTUS_BUILD_TESTS` to override.

To use Tactus from another CMake project:

```cmake
add_subdirectory(tactus)
target_link_libraries(your_app PRIVATE tactus::tactus)
```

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

The repository ships one consolidated section 3 man page under `man/tact.3`, documenting the full public API with sections for types, functions, behavior, threading, and a complete example. CMake installs it by default when `TACTUS_INSTALL_MAN` is `ON` (`ON` by default) into `${CMAKE_INSTALL_MANDIR}/man3`, and the Zig build installs it into `share/man/man3`. With the default `/usr/local` prefix:

```sh
MANPATH=/usr/local/share/man man 3 tact
```

To disable man installation in CMake, configure with `-DTACTUS_INSTALL_MAN=OFF`. The source pages can also be read directly:

```sh
man -l man/tact.3
```

### Direct compilation (Linux)

```sh
# X11 backend
cc -std=c11 -O2 -DTACTUS_HAS_X11=1 -Iinclude \
    src/tactus.c src/tactus_fake.c src/tactus_hid.c src/tactus_x11.c \
    your_app.c -lX11 -lXi -lpthread

# evdev backend
cc -std=c11 -O2 -DTACTUS_HAS_EVDEV=1 -Iinclude \
    src/tactus.c src/tactus_fake.c src/tactus_hid.c src/tactus_evdev.c \
    your_app.c -lpthread

# Wayland backend (libinput + libudev)
cc -std=c11 -O2 -DTACTUS_HAS_WAYLAND=1 -Iinclude \
    src/tactus.c src/tactus_fake.c src/tactus_hid.c src/tactus_wayland.c \
    your_app.c -linput -ludev -lpthread
```

On Windows, compile `src/tactus.c`, `src/tactus_fake.c`, `src/tactus_hid.c`, and `src/tactus_win32.c` with `-DTACTUS_HAS_WIN32=1 -Iinclude` and link `-luser32 -lhid` (XInput and WinRT Gaming Input are loaded dynamically at runtime). On macOS, compile `src/tactus.c`, `src/tactus_fake.c`, `src/tactus_hid.c`, and `src/tactus_macos.c` with `-DTACTUS_HAS_MACOS=1 -Iinclude` and link `-framework IOKit -framework CoreFoundation -framework Carbon -framework CoreServices -framework Foundation -framework GameController -lobjc`.

### Zig

To run the C and Zig tests (including compiling the generic Zig example), then build the static library and header into `zig-out/`:

```sh
zig build test
zig build
```

To build only the generic Zig example: `zig build example`.

On Linux, the Zig build enables the X11, Wayland, and evdev backends by default. Disable any optional backend whose development libraries are unavailable or unwanted, for example `zig build test -Dx11=false -Dwayland=false`, or pass the corresponding `x11`/`wayland`/`evdev` options through dependency arguments. When enabled, X11 needs `X11`/`Xi`, Wayland needs `libinput` and `libudev`, and all Linux builds link pthreads; disabling a backend also avoids its source/library requirements.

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

The module includes the C sources and the target-appropriate backend and libraries. On Linux the Zig build links X11/Xi, libinput, libudev, and pthread by default, with the optional backends controlled by the `x11`, `wayland`, and `evdev` options; on macOS it links IOKit, CoreFoundation, Carbon, CoreServices, Foundation, GameController, and objc; on Windows it links user32 and hid (XInput and WinRT Gaming Input are loaded dynamically). The C header is exposed as `@import("tactus").c`; the binding also exposes backend/event/role/device-class constants, event/contact/gesture/output/gamepad-layout types, event/device snapshot wrappers, output and label helpers, and version constants.

## Usage

The complete examples below are also kept in the repository as [`examples/generic.c`](examples/generic.c) and [`examples/generic.zig`](examples/generic.zig).

Control and axis events are emitted only while `tact_set_capture` has been called with both `focused` and `captured` non-zero. Device addition and removal events are topology and may still be observed while input is gated off.

Call `tact_set_capture` from the thread that owns focus/capture state (usually the window/main thread), and call `tact_drain` from a single consumer loop. To react faster than the render rate, run that consumer independently of rendering.

### C

This complete example creates an automatic backend, reports availability, logs the initial device snapshot, drains events in a finite demo loop, compares standard roles directly, looks up arbitrary controls through metadata, checks the dropped-event counter, and shuts down cleanly.

```c
#include <inttypes.h>
#include <stdio.h>
#include <tactus.h>

static void print_devices(const tact *input) {
    tact_device_list *devices = tact_load_devices(input);
    if (!devices) {
        fprintf(stderr, "tactus: snapshot allocation failed\n");
        return;
    }
    printf("devices: %" PRIu32 "\n", devices->count);
    for (uint32_t i = 0; i < devices->count; ++i) {
        const tact_device_info *device = &devices->items[i];
        printf("  [%" PRIu32 "] %s (%" PRIu32 " controls)\n",
               device->id,
               device->name ? device->name : "(unnamed)",
               device->control_count);
        for (uint32_t j = 0; j < device->control_count; ++j) {
            const tact_control_info *control = &device->controls[j];
            printf("    control %" PRIu32 ": %s value=%" PRId32
                   " flags=0x%" PRIx32 "\n",
                   control->id,
                   control->name ? control->name : "(unnamed)",
                   control->value,
                   control->flags);
        }
    }
    tact_unload_devices(devices);
}

static void describe_control(
    const tact *input, uint32_t device_id, uint32_t control_id) {
    /* Demo only: a real application normally caches snapshots and refreshes
     * them on DEVICE_ADDED/DEVICE_REMOVED instead of loading per event. */
    tact_device_list *devices = tact_load_devices(input);
    if (!devices) return;

    const tact_device_info *device =
        tact_find_device(devices, device_id);
    const tact_control_info *control =
        device ? tact_find_control(device, control_id) : NULL;
    if (control) {
        printf("control %" PRIu32 "/%" PRIu32
               ": kind=%d role=%d native=%" PRIu32 ":0x%" PRIx32
               " usage=0x%" PRIx32 ":0x%" PRIx32 "\n",
               device_id, control_id,
               (int)control->kind, (int)control->role,
               control->native_type, control->native_code,
               control->usage_page, control->usage);
    }
    tact_unload_devices(devices);
}

int main(void) {
    tact *input = tact_create(TACT_BACKEND_AUTO);
    if (!input) {
        fprintf(stderr, "tactus: allocation or backend selection failed\n");
        return 1;
    }

    const tact_capabilities *caps = tact_capabilities_get(input);
    if (!caps || caps->backend == TACT_BACKEND_NONE) {
        fprintf(stderr, "tactus unavailable: %s\n",
                caps && caps->unavailable_reason
                    ? caps->unavailable_reason
                    : "unknown reason");
        tact_destroy(input);
        return 1;
    }
    printf("tactus %s on %s\n", TACT_VERSION_STRING,
           caps->backend_name ? caps->backend_name : "unknown");

    print_devices(input);

    if (tact_set_capture(input, 1, 1) != 0) {
        tact_destroy(input);
        return 1;
    }

    tact_event events[64];
    /* Finite demo loop. A real application drains until it quits. */
    for (unsigned tick = 0; tick < 1000; ++tick) {
        size_t n;
        while ((n = tact_drain(input, events, 64)) > 0) {
            for (size_t i = 0; i < n; ++i) {
                const tact_event *e = &events[i];
                if (tact_event_is_device_added(e)) {
                    printf("added device %" PRIu32 "\n", e->device_id);
                } else if (tact_event_is_device_removed(e)) {
                    printf("removed device %" PRIu32 "\n", e->device_id);
                } else if (tact_event_is_control(e)) {
                    if (e->role == TACT_ROLE_KEY_W && e->value != 0) {
                        puts("W down");
                    } else if (e->role == TACT_ROLE_GAMEPAD_SOUTH) {
                        printf("south=%" PRId32 "\n", e->value);
                    } else if (e->role == TACT_ROLE_NONE) {
                        describe_control(input, e->device_id, e->control_id);
                    }
                } else if (tact_event_is_axis(e)) {
                    if (e->role == TACT_ROLE_POINTER_X) {
                        printf("pointer dx=%" PRId32 "\n", e->value);
                    } else if (e->role == TACT_ROLE_GAMEPAD_LEFT_STICK_X) {
                        printf("stick x=%" PRId32 "\n", e->value);
                    } else if (e->role == TACT_ROLE_NONE) {
                        describe_control(input, e->device_id, e->control_id);
                    }
                }
            }
        }
    }

    const uint64_t dropped = tact_dropped_count(input);
    if (dropped != 0) {
        fprintf(stderr,
                "tactus: dropped %" PRIu64 " events; reload a snapshot\n",
                dropped);
    }

    tact_set_capture(input, 0, 0);
    tact_destroy(input);
    return 0;
}
```

### Zig

The Zig example mirrors the C example using the thin bindings.

```zig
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
    const input = tactus.create(tactus.backend_auto) orelse {
        std.debug.print("tactus: allocation or backend selection failed\n", .{});
        return;
    };
    defer tactus.destroy(input);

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

    const dropped = tactus.droppedCount(input);
    if (dropped != 0) {
        std.debug.print("tactus: dropped {d} events; reload a snapshot\n", .{dropped});
    }

    _ = tactus.setCapture(input, false, false);
}
```

## Generic input API

Tactus has one flat C API in `<tactus.h>`:

| Area | Functions |
|---|---|
| Handle and availability | `tact_create`, `tact_create_preferred`, `tact_destroy`, `tact_capabilities_get`, `tact_backend_info_get` |
| Capture and event loop | `tact_set_capture`, `tact_drain`, `tact_drain_timed`, `tact_dropped_count`, `tact_statistics_get`, `tact_now_ns` |
| Device/control metadata | `tact_load_devices`, `tact_unload_devices`, `tact_find_device`, `tact_find_control`, `tact_find_control_by_role` |
| Outputs and labels | `tact_set_output`, `tact_rumble`, `tact_send_output_report`, `tact_gamepad_button_label` |
| Event helpers | `tact_event_is_device_added`, `tact_event_is_device_removed`, `tact_event_is_control`, `tact_event_is_axis`, `tact_event_is_contact`, `tact_event_is_gesture`, `tact_event_is_text`, `tact_event_is_synthetic`, `tact_event_is_resync` |

The common path is `tact_create`, `tact_set_capture`, and `tact_drain`. Standard controls are identified directly by `tact_event.role`; load a device snapshot when you need arbitrary-control metadata, ranges, names, or device inventories.

Public value structs and enums include `tact_event`, `tact_event_data`, `tact_event_time`, `tact_timestamp_source`, `tact_statistics`, `tact_backend_info`, `tact_contact_event`, `tact_gesture_event`, `tact_event_type`, `tact_contact_phase`, `tact_contact_tool`, `tact_gesture_kind`, `tact_gesture_phase`, `tact_device_list`, `tact_device_info`, `tact_control_info`, `tact_output_info`, `tact_output_kind`, `tact_capabilities`, `tact_backend`, `tact_device_class`, `tact_control_kind`, `tact_control_role`, `tact_gamepad_layout`, device class flags, control flags, and event flags. The header and `tact(3)` define each type and value.

## Behavior

### Events

```c
typedef struct tact_event {
    uint64_t timestamp_ns;    /* best event time on tact_now_ns() clock */
    uint32_t type;            /* tact_event_type */
    uint32_t flags;           /* TACT_EVENT_FLAG_* */
    uint32_t device_id;       /* 0 for topology events */
    uint32_t control_id;      /* device-local, 0 for topology events */
    tact_control_role role; /* portable role, 0 if arbitrary/unknown */
    int32_t  value;           /* discrete state, axis value, or gesture kind */
    uint32_t frame;           /* per-device report sequence, 0 for topology */
    tact_event_data data;     /* contact/gesture payload or Unicode codepoint */
} tact_event;
```

| `type` (`TACT_EVENT_*`) | Meaning |
|---|---|
| `DEVICE_ADDED` | A device is now present in snapshots; `device_id` is valid, `control_id = 0`, `role = TACT_ROLE_NONE`, `value = 0`, `frame = 0`. |
| `DEVICE_REMOVED` | A device was removed from snapshots; it may be preceded by synthetic neutral events if capture was active. |
| `CONTROL` | One discrete control value (button, switch, or hat). |
| `AXIS` | One scalar relative-axis delta or absolute-axis normalized value. |
| `CONTACT` | Touch/pen contact lifecycle in `data.contact` (begin, update, end, cancel). |
| `GESTURE` | Recognized gesture phase and metrics in `data.gesture`; `value` copies the gesture kind. |
| `TEXT` | One Unicode scalar value from active-layout translation in `data.codepoint`. |

Rules:

- Events are drained oldest first; `tact_drain` and `tact_drain_timed` never allocate.
- Each axis change is its own `AXIS` event. Multi-axis OS reports share `timestamp_ns` and `frame` per device; `frame` increments per submitted device frame and may wrap. The ring does not coalesce or drop duplicate values on the hot path.
- `tact_drain_timed` fills a parallel `tact_event_time` array with `event_ns` (equal to `timestamp_ns`), `receipt_ns`, `source`, `resolution_ns`, and a global enqueue `sequence` starting at 1. Events with equal timestamps are ordered deterministically by sequence.
- Native non-receipt timestamps are clamped per device so that device's event times never decrease; receipt timestamps are not clamped. Production order is authoritative, and timestamps are not guaranteed globally monotonic across devices or between native and receipt events.
- Topology events have `control_id = 0`, `role = TACT_ROLE_NONE`, `value = 0`, and `frame = 0`.
- Synthetic neutralization events use `frame = 0` and `TACT_EVENT_FLAG_SYNTHETIC`. Resync frames use their normal frame/timestamp and carry both `TACT_EVENT_FLAG_SYNTHETIC` and `TACT_EVENT_FLAG_RESYNC` (the core adds `SYNTHETIC` whenever `RESYNC` is set).
- There is deliberately no `is_down`/`is_up` helper: a hat value of `1` means north, not “down”. Interpret `value` according to the control kind and role.
- `timestamp_ns` is the best available event time in nanoseconds on the same monotonic clock as `tact_now_ns()`. Backends that expose a native event clock (evdev, Wayland/libinput, macOS IOHID) convert it to this clock and mark it `TACT_TIMESTAMP_KERNEL`. Backends or reports without a usable native timestamp use userspace receipt time marked `TACT_TIMESTAMP_RECEIPT`; synthetic, recovery, and topology events also use receipt timing. The event struct layout is unchanged, so legacy callers keep reading `timestamp_ns`; use `tact_drain_timed` when timestamp provenance, receipt time, resolution, or sequence matters.
- Only fields meaningful for an event type should be read: topology events carry no control payload, while `CONTACT`, `GESTURE`, and `TEXT` populate the matching `tact_event_data` union member.

### Metadata and value encoding

A device snapshot contains `tact_device_list { count, items }` and deep-owned `tact_device_info` records (`id`, `class_flags`, optional `vendor_id`/`product_id`/`bus`, `name`, `control_count`, `controls`). Each `tact_control_info` contains:

- `id`: dense device-local control ID starting at 1; stable while connected and never reused on that device.
- `kind`: button, switch, hat, relative axis, or absolute axis.
- `flags`: `TACT_CONTROL_FLAG_VALUE_VALID` when `value` is known, and `TACT_CONTROL_FLAG_BIPOLAR` on signed absolute axes.
- `role`: portable semantic role where available, otherwise `TACT_ROLE_NONE`.
- `usage_page`, `usage`: optional USB HID alias; zero means unavailable. Do not use localized names as binding identifiers.
- `native_type`, `native_code`: backend-specific identities for fallback/binding arbitrary controls.
- `min_value`, `max_value`, `neutral_value`: declared value range and neutral point.
- `value`: last known snapshot value; check `VALUE_VALID`.
- `name`, `unit`: diagnostics/UI only. Relative axes use raw deltas in the declared unit (for example `count` or `120 per detent`); absolute axes use `normalized`.

| Control kind | Encoding |
|---|---|
| Button | `0` = up, `1` = down. No auto-repeat synthesis; keyboard repeat events from the OS are not turned into extra presses. |
| Switch | Persistent `0`/`1` state (for example lid closed or tablet mode). Not treated as held input and never synthetically neutralized. |
| Hat | `0` = neutral, then `1..8` clockwise from north: N, NE, E, SE, S, SW, W, NW. Linux evdev pairs independent `ABS_HATnX/Y` axes into one hat per frame. |
| Relative axis | Raw integer delta in the metadata unit. Mouse motion preserves counts; wheels use 120 units per detent (with high-resolution v120 where available). Relative axes are not stored in snapshots. |
| Absolute axis | Fixed-point normalized value. Bipolar axes use `[-TACT_AXIS_FULL_SCALE, +TACT_AXIS_FULL_SCALE]`; unilateral axes use `[0, TACT_AXIS_FULL_SCALE]`, where `TACT_AXIS_FULL_SCALE = 1 << 30` (`1073741824`). |

Absolute normalization is integer linear scaling with nearest-integer rounding and saturation: clamp raw to the logical range, map linearly to the target range, round ties by incrementing when `2 * remainder >= logical_span`, and add the target minimum. No deadzone, acceleration, smoothing, or calibration is applied. A physical rest position is not guaranteed to be exactly zero on an asymmetric or imperfectly centered device; higher layers may calibrate using metadata and observed neutral values.

### Capture, hotplug, snapshots, and overflow

- **Capture inactive:** control and axis input is not accepted and produces no live events. Device addition/removal topology events are still emitted.
- **Entering capture** (`focused && captured` becomes true): the backend discards stale queued reports (`flush`) and, if it supports state queries, submits current button/hat/switch/absolute-axis values with `SYNTHETIC | RESYNC`. Callers that only want physical transitions can ignore `RESYNC` events. Repeating the same capture state is a no-op.
- **Leaving capture** (focus or capture lost): Tactus emits synthetic neutral events for valid non-neutral buttons, hats, and absolute axes (`0`, `0`, and metadata `neutral_value` respectively), flagged `SYNTHETIC`, in device/control order. Switches, relative axes, and already-neutral controls emit nothing. Duplicate transitions do not duplicate neutralization. If capture is left and re-entered before the input thread observes the change, the release neutralization is still emitted before the new entry's flush/resync.
- **Device addition:** metadata is registered and visible in snapshots before `DEVICE_ADDED` is published. Initial control values are in metadata; they are not delivered as live events until capture is active and a report/resync arrives.
- **Device removal:** if capture is active, neutralization events are emitted first, then the device is removed from snapshots, then `DEVICE_REMOVED` is emitted. If capture is inactive, only `DEVICE_REMOVED` is emitted. Event records still carrying the removed `device_id` remain unambiguous. Shutdown via `tact_destroy` joins the input thread and releases remaining registry entries without publishing `DEVICE_REMOVED` events; stop consumers before destroying the handle.
- **Snapshots:** `tact_load_devices` returns a fully owned deep copy of all devices currently registered; lists remain valid even after `tact_destroy` and must be released with `tact_unload_devices` (`NULL` is a no-op). An empty list is a non-NULL struct with `count == 0` and `items == NULL`. Snapshot values update when accepted input enters the core, not when events are drained. `tact_find_device(devices, 0)` and `tact_find_control(device, 0)` return `NULL`; `tact_find_control_by_role` returns the first matching control (including a `TACT_ROLE_NONE` control when asked for `TACT_ROLE_NONE`). `tact_load_devices` returns `NULL` on allocation failure.
- **Ring and overflow:** the ring holds 2048 events and reserves the upper 512 slots for topology, synthetic, and resync events. Ordinary live input is accepted only while ordinary occupancy is below 1536; further ordinary events are rejected, counted in `tact_dropped_count`, and never overwrite queued events. Critical events may use the reserve and are dropped/counted only if all 2048 slots are occupied. Drops are not retried and can leave gaps; when `tact_dropped_count` increases, reload a snapshot to reconcile current state. `tact_dropped_count` is cumulative for the handle lifetime.
- **Telemetry:** `tact_statistics_get` reports enqueue attempts, accepted count, total drops split into `ordinary_dropped` and `critical_dropped`, current occupancy, `ring_high_water` (maximum observed occupancy), the last accepted event's timestamp/receipt/source/resolution/sequence, accepted-event `source_counts` indexed by `tact_timestamp_source`, and the 2048/1536 ring limits. Counters are lifetime-cumulative and never alter ring admission. `tact_backend_info_get` reports selection and timestamp hints plus `fallback_attempts` and a human-readable `diagnostics` log.
- **State query limitations:** only backends with `TACT_CAP_STATE_QUERY` (currently evdev and fake) resync current state on capture entry. Others emit no synthetic resync frame on entry, so stale held state is not reconstructed until a fresh report arrives.

### Physical keyboard identity

Keyboard roles identify physical key positions (USB HID keyboard usages / physical layout positions), not symbols produced by the active layout. The names are US-position names: on a French AZERTY layout, the physical key at the US `Q`/HID usage `0x14` position reports `TACT_ROLE_KEY_Q`, not the symbol printed on the keycap. X11, Win32, and macOS additionally emit `TACT_EVENT_TEXT` Unicode scalars by translating presses through the active layout (including dead-key state where supported); evdev and Wayland expose physical roles only. Full IME composition and layout-dependent binding semantics remain with the application.

| Backend | Physical keyboard identity |
|---|---|
| evdev | Linux evdev key code -> semantic role and USB HID usage alias (page `0x07` for keyboard, page `0x0C` for media keys). |
| Wayland | Linux libinput key code -> the same physical role table; metadata `native_type = EV_KEY`, `native_code` is the Linux code, `usage_page = 0x07`, and `usage` is not populated on keyboard keys. |
| X11 | X11 keycode minus 8 -> Linux key code -> same physical role table; metadata `native_type = 1` (keycode), `native_code` is the X11 keycode, `usage_page = 0x07`, and `usage` is not populated. |
| Win32 | VKey plus scan code/`RI_KEY_E0` disambiguation -> physical role; standard aggregate metadata `native_type = 2` (keyboard), `native_code` is the HID keyboard usage, `usage_page = 0x07`, and `usage` is that HID usage. Raw HID keyboard controls use `native_type = 3` (HID) and `native_code = (usage_page << 16) \| usage`. |
| macOS | USB HID keyboard-page usage -> physical role; metadata `native_type = 1` (HID), `native_code = (usage_page << 16) \| usage`, `usage_page = 0x07`, and `usage` is the HID usage. |

Physical key identity follows the table above across backends; active-layout text is provided separately where `TACT_CAP_TEXT` is advertised.

### Backends

| Backend | Implementation | Capabilities (`flags`) | Timestamp behavior | Current coverage |
|---|---|---|---|---|
| `TACT_BACKEND_X11_XI2` (`tactus_x11.c`) | XInput2 2.1+ raw events via Xlib/Xi | `TACT_CAP_HOTPLUG \| TACT_CAP_CONTACTS \| TACT_CAP_TEXT` | Receipt time (`TACT_TIMESTAMP_RECEIPT`, resolution 0); server event time is not mapped. | Dynamic XI2 slave/floating enumeration: relative pointer motion, pointer buttons, scroll valuators or buttons 4–7 as 120-unit wheel axes, relative valuators, normalized absolute valuators, physical keyboard roles, XI2 2.2 touch contacts, XIM/XLookupString layout text with dead keys, hierarchy/device-change rescans, exact device-ID attribution. No state query, gestures, or outputs. |
| `TACT_BACKEND_WAYLAND` (`tactus_wayland.c`) | libinput 1.19+ + libudev reading `/dev/input` devices | `TACT_CAP_HOTPLUG \| TACT_CAP_CONTACTS \| TACT_CAP_GESTURES \| TACT_CAP_OUTPUT` | libinput event `time_usec` converted to `TACT_TIMESTAMP_KERNEL` ns, resolution 1000; zero/invalid/overflow falls back to receipt. | Relative pointer motion/buttons, wheel v120 and continuous/finger scroll axes (nonzero deltas only), physical keyboard controls, lid/tablet-mode/keypad-slide switches, tablet tools/contacts, touch contacts, swipe/pinch/hold gesture phases, tablet pads, LED outputs and force-feedback rumble via the evdev node, dynamic device add/remove. Bus metadata is filled when built against libinput 1.26+. No state query; no gamepads/joysticks/text. |
| `TACT_BACKEND_EVDEV` (`tactus_evdev.c`) | Direct `/dev/input/event*` polling + inotify hotplug | `TACT_CAP_HOTPLUG \| TACT_CAP_STATE_QUERY \| TACT_CAP_CONTACTS \| TACT_CAP_OUTPUT` | `EVIOCSCLOCKID(CLOCK_MONOTONIC)` plus report `input_event.time` as `TACT_TIMESTAMP_KERNEL`, resolution 1000; rejected ioctl logs a diagnostic and that device falls back to receipt. Recovery/state query uses receipt. | Broad generic coverage: keyboard/media/pointer/gamepad/joystick/tablet/generic buttons, relative pointer/wheel axes (including v120 hi-res), normalized absolute axes, paired hats, switches, protocol-B multi-touch contacts, keyboard LED outputs and force-feedback rumble, hotplug, resync. No text or gestures. |
| `TACT_BACKEND_WIN32` (`tactus_win32.c`) | Raw Input via a message-only window and `WM_INPUT`; dynamic XInput and WinRT Gamepad adapters | `TACT_CAP_HOTPLUG \| TACT_CAP_CONTACTS \| TACT_CAP_TEXT \| TACT_CAP_OUTPUT` | Receipt time (`TACT_TIMESTAMP_RECEIPT`, per-event resolution 0); backend info hint reports nominal QueryPerformanceCounter granularity. | Standard raw mouse/keyboard aggregates plus Raw Input HID collections (buttons, hats, axes, consumer controls, digitizer contacts, writable LEDs/reports), active-layout text with dead keys, message-loop plus XInput and WinRT Gamepad adapters with sticks/triggers/buttons/rumble, device-change rescans. No state query, absolute mouse reports, or gestures. |
| `TACT_BACKEND_MACOS_HID` (`tactus_macos.c`) | IOHIDManager element callbacks on a CFRunLoop; dynamic GameController adapter | `TACT_CAP_HOTPLUG \| TACT_CAP_CONTACTS \| TACT_CAP_TEXT \| TACT_CAP_OUTPUT` | IOHID kernel timestamps converted through the mach time base as `TACT_TIMESTAMP_KERNEL` with converted resolution; unavailable conversion and GameController adapter events use receipt. | IOHIDManager matching for pointer/keyboard/keypad/joystick/gamepad/multi-axis/system-control, Consumer Control, and digitizer collections; generic controls, digitizer contacts, active-layout text with dead keys, LED/output/feature-report outputs, GameController gamepads via Objective-C runtime, hotplug add/remove. Requires Input Monitoring permission. No state query, gestures, or rumble. |
| `TACT_BACKEND_FAKE` (`tactus_fake.c`) | Deterministic in-process test backend | `TACT_CAP_HOTPLUG \| TACT_CAP_STATE_QUERY \| TACT_CAP_CONTACTS \| TACT_CAP_GESTURES \| TACT_CAP_TEXT \| TACT_CAP_OUTPUT` | Receipt by default; test hooks can inject explicit timestamp metadata for ordering and telemetry tests. | Test-only generic device/frame/resync/removal/barrier/contact/gesture/text/output controls. Never selected by `TACT_BACKEND_AUTO`. |

Backend selection:

- `TACT_BACKEND_AUTO` never selects the fake backend. On macOS it tries `MACOS_HID`; on Windows it tries `WIN32`. On Linux/Unix it tries compiled backends in the fixed order `EVDEV` → `WAYLAND` → `X11_XI2`, then reports `TACT_BACKEND_NONE` if none can start.
- Each automatic candidate is actually attempted on the input thread until one initializes. A failed candidate's reason is appended to `tact_backend_info.diagnostics`, `fallback_attempts` counts failed starts, and the next compiled candidate is tried. All candidates failing yields a handle with `TACT_BACKEND_NONE` and an `unavailable_reason`.
- `tact_create_preferred(candidates, count)` tries an explicit ordered list of concrete backends with the same runtime fallback. Empty/NULL/invalid lists containing `AUTO`, `NONE`, or unknown enum values are rejected with `NULL`; valid backends not compiled for the target are skipped and logged in diagnostics. Use this when backend preference must be deterministic.
- `TACT_BACKEND_NONE` creates a valid disabled handle with `backend = NONE` and a reason.
- An explicit `tact_create` request for a backend that is invalid or not compiled into the library returns `NULL`; explicit requests are strict and never silently fall back to another backend. Allocation failure also returns `NULL`.
- If a compiled explicit backend fails to initialize, or the input thread cannot start, `tact_create` still returns a handle whose capabilities report `TACT_BACKEND_NONE`, `flags = 0`, `backend_name = "none"`, and a non-NULL `unavailable_reason`; `tact_backend_info_get` reports the failed attempt and diagnostics.
- Backend timestamp support differs: Linux gets native kernel timing from evdev (`EVIOCSCLOCKID` + `input_event.time`) or Wayland/libinput, macOS IOHID from kernel timestamps, while X11 and Win32 report receipt timing. Check `tact_backend_info_get` hint fields and per-event `tact_event_time.source`.

### Threading

| Operation | Thread / lifetime rule |
|---|---|
| `tact_create`, `tact_destroy` | One owner, at startup and shutdown; do not race other calls on the same handle. `destroy` wakes and joins the input thread and frees its metadata. |
| `tact_set_capture` | One designated thread (usually window/main); wakes the input thread when state changes. Repeating the current state is a no-op. Returns `-1` for `NULL`, otherwise `0`. |
| `tact_drain`, `tact_drain_timed` | One consumer thread per handle, sharing the single-consumer rule between both functions. Copy drained events and optional parallel timestamp metadata out; no allocation occurs. |
| `tact_load_devices` and snapshot access/free | Any thread. Loading briefly synchronizes with the input thread/device registry, allocates the snapshot outside the drain path, and snapshots remain owned by the caller until `tact_unload_devices`. |
| `tact_capabilities_get`, `tact_dropped_count`, `tact_statistics_get`, `tact_backend_info_get`, `tact_now_ns` | Any thread after creation returns. The capabilities pointer and backend-info strings are borrowed from the handle and valid until destroy; counters are atomic snapshots and cumulative. |

`tact_capabilities_get(NULL)` returns `NULL`; `tact_create_preferred` returns `NULL` for invalid or empty candidate lists; `tact_drain`/`tact_drain_timed` with `NULL` arguments or zero capacity return `0`; `tact_dropped_count(NULL)` returns `0`; `tact_statistics_get` and `tact_backend_info_get` return `-1` for `NULL` handles or outputs; `tact_unload_devices(NULL)` is a no-op. `tact_destroy(NULL)` is a no-op.

## Versioning, ABI, and security

Tactus 1.1.0 is the current stable API/ABI release, extending the first stable
1.0 line. The public interface is the declarations in `include/tactus.h`
documented by `tact(3)`. Semantic versioning (MAJOR.MINOR.PATCH) applies. For
the 1.x line:

- Existing public function names, signatures, calling convention, and ABI layouts are preserved. New functions and types may be added in minor releases; nothing is removed or incompatibly changed before 2.0.0.
- Public enum constants and macros keep their numeric values and meanings; new values use unused explicit numbers or bits.
- Existing public struct and union sizes, field order, field types, and alignment stay unchanged. New data uses new types or functions rather than adding fields to existing public structs.
- On Unix, shared libraries use `SOVERSION` 1 (`libtactus.so.1`); the package/library name remains `tactus` and the header remains `<tactus.h>`.
- Internal implementation symbols and test hooks are private and hidden from the shared-library ABI; only public `TACT_API` functions are exported and checked against the export allowlist.

Release notes for 1.1.0:

- **Intentional timestamp clarification:** `tact_event.timestamp_ns` now carries the best available native event timestamp converted to the `tact_now_ns()` monotonic nanosecond clock where a backend provides one, falling back truthfully to receipt time. In 1.0 this field was documented as read/handled receipt time. The field layout and clock are unchanged, so source code remains ABI/source compatible, but callers comparing timestamps across releases should account for native event timing and inspect provenance through the new APIs.
- Added `tact_drain_timed`, `tact_event_time`, `tact_timestamp_source`, `tact_statistics`, `tact_statistics_get`, `tact_backend_info`, `tact_backend_info_get`, and `tact_create_preferred`.
- Added per-device non-decreasing native timestamp clamping, global enqueue sequence tie-breaking, truthful per-backend provenance (evdev/Wayland/macOS native paths; X11/Win32 receipt paths), ring high-water/drop/source telemetry, and ordered backend initialization fallback for `AUTO` and preferred candidates.
- Added timestamp/source/fallback/stress coverage to C, uinput, and Zig tests, plus updated bindings and documentation. Real 8 kHz mouse/keyboard hardware latency/drop-rate validation and Windows/macOS hardware verification remain pending, as noted above.

A major version bump is required to remove or rename public declarations or to
change public layouts, numeric constants, or behavior incompatibly. Release
tags are created only after static/shared CMake tests, sanitizers, Zig tests,
install/consumer smoke, man-page coverage/lint, and the export check pass.

Runtime verification is currently uneven: Linux evdev has automated
core/fake/uinput tests, while X11, Wayland, Windows, and macOS backends are
compile/unit-tested in CI and still need hardware verification on real
sessions/devices. Those backends are supported by design and compilation but
are not hardware-certified yet; test reports are welcome.

## Contributing

Pull requests are welcome, including bug fixes, bindings for other languages, platform backend testing, mapping-table corrections, device reports/descriptors, and documentation improvements.

Useful contributions especially include Windows/macOS platform verification, additional backend coverage, accurate mapping tables, and tests using the fake or evdev/uinput backends. Contact, gesture, text, output, and gamepad-label support is part of the compact 1.0 API; extend existing mappings and descriptors rather than adding parallel platform-specific surfaces.

## Motivations

This library was developed as part of a videogame I'm developing in [raylib](https://www.raylib.com/).

On a quest to achieve the lowest possible input delays and latency, I settled on the idea to multi-thread, separating the input thread from the main game rendering thread, similar to what [osu!lazer](https://github.com/ppy/osu-framework/wiki/Threading) does. The generic device/control/event model grew from wanting the same low-latency transport for gamepads, joysticks, wheels, and other raw device controls.

## License

[Mozilla Public License 2.0](LICENSE) (MPL-2.0).

---

<div align="center">

</> w/ <3 @ [akai_hana](https://github.com/akai-hana)

</div>
