# Generic input details

Tactus exposes one backend-independent model: devices contain controls and
optional outputs, and the input stream carries timestamped topology, control,
axis, contact, gesture, and optional text events.  This document records the
details behind the README: fixed-point normalization, control encoding,
semantic roles, backend mapping matrices, ownership and threading rules, and
current platform limitations.

The public contract is declared in [`include/tactus.h`](../include/tactus.h)
and documented in the section 3 manual pages.  Backend behavior below
describes Tactus 0.3.0; platform boundaries are listed at the end.

## Model and metadata

A `tactus_device_info` is a snapshot of one logical device as the backend
exposes it.  It may represent a composite OS device, a single HID collection,
a kernel input node, or a virtual device.  `device_id` is nonzero and
session-local.  `class_flags` are hints (`KEYBOARD`, `POINTER`, `GAMEPAD`,
`JOYSTICK`, `MULTI_AXIS`, `TABLET`, `MEDIA`, `SWITCH`, `OTHER`) and do not
replace control metadata.

Devices may also advertise writable outputs in `tactus_device_info.outputs`
(`tactus_output_info` entries with one-based `id`, `kind`, ranges, HID/native
aliases, optional exact `report_size`, and a name).  Output writes are
asynchronous best-effort commands executed on the backend input thread.

Events are plain `tactus_event` records.  In addition to scalar
control/axis values, `tactus_event.data` is a union holding:

| Event type | Payload | Units |
|---|---|---|
| `TACTUS_EVENT_CONTACT` (5) | `data.contact` (`tactus_contact_event`) | `x`/`y`/`pressure` in `0..FULL_SCALE`; `tilt_x`/`tilt_y` in `-FULL_SCALE..FULL_SCALE`; phases BEGIN/UPDATE/END/CANCEL; tool finger/pen/eraser/palm/unknown. |
| `TACTUS_EVENT_GESTURE` (6) | `data.gesture` (`tactus_gesture_event`) | `kind` also copied to `event.value`; `x`/`y`/`delta_x`/`delta_y` and scale use `FULL_SCALE` as 1.0; rotation is millidegrees; `fingers` is the contact count. |
| `TACTUS_EVENT_TEXT` (7) | `data.codepoint` | One valid Unicode scalar value (never zero or a surrogate).  Platform dead-key composition is applied by backends that offer `TACTUS_CAP_TEXT`; full IME/composition stays with the focused application. |

Contact lifecycle is device-local: a contact ID starts with BEGIN, may receive
UPDATEs, and finishes with END or CANCEL.  Capture loss and device removal
synthesize CANCEL events for active contacts with
`TACTUS_EVENT_FLAG_SYNTHETIC`.  A device's `max_contacts` gives the supported
simultaneous contact slots (core cap 64).

Each `tactus_control_info` describes one addressable control:

| Field | Meaning |
|---|---|
| `id` | Dense device-local ID starting at 1; stable while connected and not reused on that device. |
| `kind` | `BUTTON` (1), `SWITCH` (2), `HAT` (3), `RELATIVE_AXIS` (4), or `ABSOLUTE_AXIS` (5). |
| `flags` | `TACTUS_CONTROL_FLAG_VALUE_VALID` when the snapshot `value` is known; `TACTUS_CONTROL_FLAG_BIPOLAR` on signed absolute axes. |
| `role` | Portable semantic role, or `TACTUS_ROLE_NONE` for an arbitrary or unmapped control. |
| `usage_page`, `usage` | Optional USB HID usage alias, big-usage style page and usage numbers; zero means unavailable. |
| `native_type`, `native_code` | Backend-native identifiers for deduplication and binding arbitrary controls. |
| `min_value`, `max_value` | Declared value range. |
| `neutral_value` | Value used when neutralizing; normally 0 for buttons, hats, and bipolar axes. |
| `value` | Last accepted value known to the core. |
| `name`, `unit` | Diagnostic/UI strings only; never binding identifiers. |

`tactus_find_control_by_role` returns the first control with the requested
role, including a `TACTUS_ROLE_NONE` control when asked for `NONE`.
`tactus_find_device(devices, 0)` and `tactus_find_control(device, 0)` return
`NULL`.  Device and control IDs are opaque; do not persist them across runs or
treat them as product identifiers.

### Value encoding

| Kind | Values and events |
|---|---|
| Button | `0` up, `1` down.  Keyboard repeat values are not synthesized or forwarded as extra presses. |
| Switch | Persistent `0`/`1` state.  Switches are not neutralized when capture is lost. |
| Hat | `0` neutral, then `1..8` clockwise from north: N, NE, E, SE, S, SW, W, NW. |
| Relative axis | Raw integer delta in the unit declared by metadata.  Relative values are never stored in snapshots. |
| Absolute axis | Normalized fixed-point value: `[-TACTUS_AXIS_FULL_SCALE, +TACTUS_AXIS_FULL_SCALE]` when `BIPOLAR` is set, otherwise `[0, TACTUS_AXIS_FULL_SCALE]`. |

`TACTUS_AXIS_FULL_SCALE` is `1073741824` (`1 << 30`).  Pointer counts and
wheel units are otherwise preserved: wheels use 120 units per detent where the
backend reports standard wheel data, and high-resolution/continuous sources
stay in their native units when no detent size is known.

Buttons, switches, and hats are carried by `TACTUS_EVENT_CONTROL`; relative
and absolute axes are carried by `TACTUS_EVENT_AXIS`.  Multi-control OS reports
share `timestamp_ns` and a per-device `frame`; `frame` starts at 1 for the
first submitted frame on a device and may wrap.  Topology and synthetic
neutralization events use `frame = 0`.  A timestamp records when Tactus read
or handled the event, not a hardware timestamp.

## Absolute axis normalization

Header: `normalization formula` / anchor:
<a id="absolute-axis-normalization"></a>

Absolute axes are normalized only when a backend exposes a logical minimum and
maximum.  Tactus never applies a deadzone, acceleration, calibration, curve,
or smoothing.  The helper implementing the contract is
`tactus_normalize_axis(raw, logical_min, logical_max, target_min, target_max,
out)`.

Let:

- `lmin = logical_min`, `lmax = logical_max`, `lspan = lmax - lmin > 0`
- `tmin = target_min`, `tmax = target_max`, `tspan = tmax - tmin > 0`
- `r = clamp(raw, lmin, lmax)`
- `delta = r - lmin`
- `numerator = delta * tspan`, computed with exact integer arithmetic
- `q = floor(numerator / lspan)`, `rem = numerator mod lspan`

The normalized value is:

```text
value = tmin + q + (rem * 2 >= lspan ? 1 : 0)
```

Equivalently, it rounds `tmin + delta * tspan / lspan` to the nearest integer,
with exact ties rounded upward (toward `+infinity`) because
`2 * rem >= lspan`.  It saturates at `tmin`/`tmax` only through the input
clamp; because `0 <= delta <= lspan`, the rounded result is already inside the
target range.  Invalid ranges (`lmax <= lmin` or `tmax <= tmin`) and `NULL`
output return 0 and leave `*out` unchanged.

Examples:

| Raw | Logical range | Target range | Result |
|---:|---|---|---:|
| 0 | 0..255 | 0..1073741824 | 0 |
| 127 | 0..255 | 0..1073741824 | 534765536 |
| 128 | 0..255 | 0..1073741824 | 538976288 |
| 255 | 0..255 | 0..1073741824 | 1073741824 |
| 1 | 0..2 | 0..1 | 1 (exact tie rounds upward) |
| 1 | 0..3 | 0..2 | 1 |
| 2 | 0..3 | 0..2 | 1 |
| -32768 | -32768..32767 | -1073741824..1073741824 | -1073741824 |
| 0 | -32768..32767 | -1073741824..1073741824 | 16384 |
| 32767 | -32768..32767 | -1073741824..1073741824 | 1073741824 |

For a bipolar logical range (`lmin < 0 < lmax`) the control carries
`TACTUS_CONTROL_FLAG_BIPOLAR` and the target is
`[-TACTUS_AXIS_FULL_SCALE, +TACTUS_AXIS_FULL_SCALE]`.  Otherwise the target is
`[0, TACTUS_AXIS_FULL_SCALE]`.  A device's physical rest position is not
guaranteed to normalize to zero when the device's logical range is asymmetric
or imperfectly centered; applications may calibrate from metadata and observed
values.

Backends that need bitfield decoding share `tactus_hid_extract_bits` and
`tactus_hid_decode_value`: HID report fields are packed little-endian by bit
position, negative logical minima imply two's-complement sign extension over
the field width, and decoded values follow the same normalization rules.
Malformed widths, offsets, ranges, and out-of-bounds report accesses are
rejected without writing the output.

HID transport backends also share device classification and usage-to-role
mapping from `src/tactus_hid.c` (`tactus_hid_device_class`,
`tactus_hid_control_role`, and the keyboard/consumer/gamepad/pointer helpers).
Platform backends retain device discovery, report parsing, event loops,
session/permission handling, and native output transport.

## Semantic roles

Role constants are stable numeric enum values used directly in events and
control metadata.  `TACTUS_ROLE_NONE` (0) means no portable semantic label is
assigned; use `control_id`, HID usage, or native metadata.  Roles describe
physical controls, not active-layout symbols.

| Group | Roles |
|---|---|
| Pointer buttons | `POINTER_BUTTON_LEFT`, `RIGHT`, `MIDDLE`, `BACK`, `FORWARD` |
| Pointer axes | `POINTER_X`, `POINTER_Y`, `WHEEL_X`, `WHEEL_Y` |
| Keyboard letters | `KEY_A` through `KEY_Z` |
| Keyboard digits | `KEY_0` through `KEY_9` |
| Function keys | `KEY_F1` through `KEY_F12` |
| Editing/navigation | `KEY_ESCAPE`, `TAB`, `CAPS_LOCK`, `BACKSPACE`, `ENTER`, `SPACE`, `INSERT`, `DELETE`, `HOME`, `END`, `PAGE_UP`, `PAGE_DOWN`, `UP`, `DOWN`, `LEFT`, `RIGHT` |
| Modifiers | `KEY_LEFT_SHIFT`, `RIGHT_SHIFT`, `LEFT_CONTROL`, `RIGHT_CONTROL`, `LEFT_ALT`, `RIGHT_ALT`, `LEFT_SUPER`, `RIGHT_SUPER` |
| Punctuation | `KEY_MINUS`, `EQUAL`, `LEFT_BRACKET`, `RIGHT_BRACKET`, `BACKSLASH`, `SEMICOLON`, `APOSTROPHE`, `GRAVE`, `COMMA`, `PERIOD`, `SLASH` |
| Keypad | `KEY_KP_0`..`KEY_KP_9`, `KP_DECIMAL`, `KP_DIVIDE`, `KP_MULTIPLY`, `KP_SUBTRACT`, `KP_ADD`, `KP_ENTER` |
| Locks/system | `KEY_NUM_LOCK`, `KEY_PRINT_SCREEN`, `KEY_SCROLL_LOCK`, `KEY_PAUSE`, `KEY_MENU` |
| Gamepad buttons | `GAMEPAD_SOUTH`, `EAST`, `WEST`, `NORTH`, `DPAD_UP`, `DPAD_DOWN`, `DPAD_LEFT`, `DPAD_RIGHT`, `LEFT_SHOULDER`, `RIGHT_SHOULDER`, `LEFT_TRIGGER`, `RIGHT_TRIGGER`, `LEFT_STICK_BUTTON`, `RIGHT_STICK_BUTTON`, `START`, `SELECT`, `HOME` |
| Gamepad axes | `GAMEPAD_LEFT_STICK_X`, `LEFT_STICK_Y`, `RIGHT_STICK_X`, `RIGHT_STICK_Y` |
| Joystick/multi-axis | `JOYSTICK_X`, `Y`, `Z`, `RX`, `RY`, `RZ`, `SLIDER`, `DIAL`, `WHEEL` |
| Media keys | `MEDIA_PLAY_PAUSE`, `MEDIA_STOP`, `MEDIA_NEXT`, `MEDIA_PREVIOUS`, `MEDIA_VOLUME_UP`, `MEDIA_VOLUME_DOWN`, `MEDIA_MUTE` |
| Switches | `SWITCH_LID`, `SWITCH_TABLET_MODE` |

Not every backend emits every role; see the coverage matrix below.  `NONE` is
also used for vendor buttons, unmapped buttons and axes, and arbitrary
controls retained through metadata.

## HID and physical keyboard matrices

Header: `physical keyboard identity` / anchor:
<a id="hid-and-physical-keyboard-matrices"></a>

Keyboard identity is physical and layout independent.  For example, the key
at the US-QWERTY `Q` position (USB HID usage `0x14`) reports
`TACTUS_ROLE_KEY_Q` even on an AZERTY or Dvorak layout; it is not translated
to the character printed on the active layout.  Text composition, IME, dead
keys, and character input belong to the platform/application.

### USB HID keyboard usages (page `0x07`)

The HID keyboard page is the canonical alias for physical keys.  macOS and
Windows raw HID use the usages directly; the Linux mapping table carries the
same usages as aliases where available.

| Usage range / value | Role |
|---|---|
| `0x04..0x1D` | `KEY_A`..`KEY_Z` in alphabetical order (`0x04` = A, `0x14` = Q, `0x1D` = Z) |
| `0x1E..0x27` | `KEY_1`..`KEY_9`, then `KEY_0` (`0x1E` = 1, `0x27` = 0) |
| `0x28..0x2C` | `ENTER`, `ESCAPE`, `BACKSPACE`, `TAB`, `SPACE` |
| `0x2D..0x38` | `MINUS`, `EQUAL`, `LEFT_BRACKET`, `RIGHT_BRACKET`, `BACKSLASH`, non-US `#` (no role), `SEMICOLON`, `APOSTROPHE`, `GRAVE`, `COMMA`, `PERIOD`, `SLASH` |
| `0x39..0x3A` | `CAPS_LOCK`, `F1` |
| `0x3B..0x45` | `F2`..`F12` |
| `0x46..0x4E` | `PRINT_SCREEN`, `SCROLL_LOCK`, `PAUSE`, `INSERT`, `HOME`, `PAGE_UP`, `DELETE`, `END`, `PAGE_DOWN` |
| `0x4F..0x52` | `RIGHT`, `LEFT`, `DOWN`, `UP` |
| `0x53..0x63` | `NUM_LOCK`, `KP_DIVIDE`, `KP_MULTIPLY`, `KP_SUBTRACT`, `KP_ADD`, `KP_ENTER`, `KP_1`..`KP_9`, `KP_0`, `KP_DECIMAL` |
| `0x64` | Non-US `\` position; Windows/macOS role `BACKSLASH`; Linux alias only (role `NONE` for `KEY_102ND`) |
| `0x65` | `KEY_MENU` (Windows/macOS raw HID; Linux `KEY_COMPOSE`/`KEY_MENU`) |
| `0x67` | `KP_EQUAL` alias in the Linux usage table; no Tactus keypad-equal role |
| `0xE0..0xE7` | Left/right Control, Shift, Alt, GUI/Super in HID order (`E0` LCtrl, `E1` LShift, `E2` LAlt, `E3` LGUI, `E4` RCtrl, `E5` RShift, `E6` RAlt, `E7` RGUI) |

Linux also maps `KEY_KPCOMMA` to `KEY_KP_DECIMAL` (HID usage alias `0x85`).
Windows standard raw keyboards additionally map `VK_OEM_102` (scan code `0x56`)
to `BACKSLASH`; macOS and Windows HID keyboard collections treat both
usages `0x31` and `0x64` as the physical `BACKSLASH` role, while `0x32`
(non-US `#`) has no role.  Mapping-table entries without a trustworthy
standard role return `TACTUS_ROLE_NONE` rather than guessing.

### Per-backend keyboard identity

| Backend | Input identity | Role derivation | Metadata |
|---|---|---|---|
| evdev | Linux `KEY_*` codes from `EV_KEY` | `src/tactus_linux_map.h`: direct physical Linux code to role; media codes to media roles | `native_type` is the EV_KEY key kind; `native_code` is the Linux code; keyboard/media pages expose HID usage aliases where known (`0x07` keyboard, `0x0C` media) |
| Wayland | libinput/Linux key codes | Same physical Linux code table | `native_type = EV_KEY`; `native_code` is the Linux code; `usage_page = 0x07` on keyboard controls; `usage` is not populated on keyboard keys |
| X11 | XI2 key class keycode | Linux code `keycode - 8` through the same physical table | `native_type = 1` (X11 keycode); `native_code` is the X11 keycode; `usage_page = 0x07`; `usage` is not populated |
| Win32 | Raw Input `RAWKEYBOARD` VKey + MakeCode + `RI_KEY_E0` | Physical mapping; scan codes distinguish keypad from navigation when Num Lock is off, E0 distinguishes extended modifiers/keypad Enter, and `VK_OEM_102` (scan code `0x56`) maps to `BACKSLASH` | Standard aggregate `native_type = 2` (keyboard), `native_code` is the canonical HID keyboard usage (`0x31` for BACKSLASH), `usage_page = 0x07`, `usage` is that HID usage; raw HID keyboard controls use `native_type = 3` and preserve both `0x31`/`0x64` usages as controls sharing the BACKSLASH role |
| macOS | IOHIDManager keyboard-page elements | USB HID keyboard usage table | `native_type = 1` (HID); `native_code = (usage_page << 16) \| usage`; `usage_page = 0x07`, `usage` is the HID usage |

Windows physical mapping also folds media VKeys (`VK_MEDIA_*`,
`VK_VOLUME_*`) and `VK_OEM_102` to the roles above.  Linux/Wayland/X11 map the
corresponding `KEY_PLAYPAUSE`, `KEY_PLAY`, `KEY_PLAYCD`, `KEY_STOP`,
`KEY_STOPCD`, `KEY_NEXTSONG`, `KEY_PREVIOUSSONG`, `KEY_VOLUMEUP`,
`KEY_VOLUMEDOWN`, and `KEY_MUTE` codes.  On all platforms, a key without a
listed role remains a generic/native control with `TACTUS_ROLE_NONE` when the
backend exposes it.

### Backend metadata conventions

| Backend | `native_type` values | `native_code` | Usage fields |
|---|---|---|---|
| evdev | Linux event type/category (key, relative, absolute, switch) | Linux key/axis/switch code | Where a trustworthy HID alias exists (`0x07` keyboard, `0x0C` media, `0x09` buttons, Generic Desktop axes/hat) |
| Wayland | `EV_KEY`, `EV_SW`, `WAYLAND_NATIVE_SCROLL_CONTINUOUS`, tablet tool/pad constants | Linux/libinput code or index | HID-style aliases on pointer/tablet axes where defined; keyboard/tablet controls use `0x07`/`0x01`/`0x0D` pages as applicable |
| X11 | `1` keycode, `2` button, `3` valuator | X11 keycode, button number, or valuator index | `0x07` for keyboard keys, `0x09` for mapped pointer buttons; valuators have no HID usage |
| Win32 | `1` mouse, `2` keyboard, `3` HID | Standard mouse control ID, keyboard HID usage, or `(page << 16) \| usage` | Aggregate pointer buttons use `0x09`; aggregate keyboard keys use `0x07`; raw HID controls carry their parsed page/usage |
| macOS | `1` HID | `(usage_page << 16) \| usage` | Parsed HID page/usage where nonzero |

## Backend mapping and coverage

### Pointer, wheel, and axis mapping

| Backend | Pointer motion | Pointer buttons | Wheel/scroll | Absolute axes | Hats | Switches |
|---|---|---|---|---|---|---|
| evdev | `REL_X`/`REL_Y` pointer roles, raw counts | `BTN_LEFT/RIGHT/MIDDLE/SIDE/BACK/EXTRA/FORWARD` mapped to the 5 pointer roles; other buttons generic | `REL_WHEEL`/`REL_HWHEEL` and `REL_WHEEL_HI_RES`/`REL_HWHEEL_HI_RES` in v120 units; `REL_DIAL` and other axes stay named relative axes | Non-`ABS_MT_*` axes queried with `EVIOCGABS`, normalized; Generic Desktop aliases X/Y/Z/RX/RY/RZ/throttle/rudder/wheel | `ABS_HAT0X..3Y` pairs combined into `HAT` controls (`0..8`) | `SW_LID` -> `SWITCH_LID`, `SW_TABLET_MODE` -> `SWITCH_TABLET_MODE`, others generic/persistent |
| Wayland | Unaccelerated libinput `dx/dy`, rounded to integer counts | 5 pointer buttons (`BTN_LEFT/RIGHT/MIDDLE/SIDE/EXTRA` roles) | Wheel v120 events -> `WHEEL_X/Y` in 120-unit steps; finger/continuous scroll axes -> separate continuous-scroll controls in continuous relative units, never invented detents; only nonzero axis deltas are emitted | Tablet tool axes only (X/Y, pressure, distance, tilt); no ordinary mouse absolute axes | None | Lid/tablet-mode switches; keypad-slide switch exposed without a semantic role |
| X11 | XI2 raw motion; relative valuators become pointer-style relative axes; pointer class selects pointer X/Y roles | Buttons 1/2/3/8/9 map to the 5 roles; other buttons without a role stay generic.  Buttons 4–7 are wheel buttons, not button controls | Scroll-class valuators scale `120 / increment` into `WHEEL_X/Y`; if no scroll class exists, buttons 4–7 produce ±120 wheel deltas on press (4/5 vertical, 6/7 horizontal) | Absolute valuators (`max > min`) normalized linearly into `0..FULL_SCALE`, or `±FULL_SCALE` when bipolar; no HID usage alias | None | None |
| Win32 | Raw mouse relative `lLastX/lLastY`; reports with `MOUSE_MOVE_ABSOLUTE` ignore motion | 5 standard mouse button flags mapped to pointer button roles | Raw `RI_MOUSE_WHEEL`/`RI_MOUSE_HWHEEL` signed deltas passed through in raw units; may be smaller than 120 | Parsed HID Generic Desktop axes use `IsAbsolute`; absolute caps normalize if not overridden; standard aggregate mouse ignores absolute motion | Parsed HID Generic Desktop Hat Switch normalized to `0..8` | None as a dedicated switch class; HID button/consumer caps may still appear as generic buttons |
| macOS | Relative pointer HID X/Y elements | HID button uses 1..5 map to left/right/middle/back/forward | HID Wheel and consumer AC Pan use `×120` scaling into wheel roles; relative axis deltas otherwise preserved | Non-relative input elements normalize; bipolar target uses `±FULL_SCALE`; digitizer axes normalize and also feed contact events when a contact collection is present | HID hat elements map `0..7` raw to `1..8` with neutral `0` | None |

#### Gamepad and joystick mapping

| Backend | Gamepad buttons | Gamepad/joystick axes | Notes |
|---|---|---|---|
| evdev | Linux `BTN_SOUTH/EAST/WEST/NORTH`, D-pad, shoulder, trigger, stick, Start/Select/Mode map to the gamepad roles; generic joystick buttons remain generic | Non-MT absolute axes on gamepad/joystick/multi-axis devices receive gamepad or joystick roles according to device class; hats pair as above | Device class is inferred from key/axis sets; generic controls get descriptive names |
| Wayland | Not mapped as gamepads | Not mapped | libinput pointer/keyboard/switch/tablet/touch path only |
| X11 | No dedicated gamepad-button table; XI2 buttons without a pointer role remain generic/native | XI2 valuators are normalized relative/absolute generic axes; pointer/floating devices get pointer roles by label/fallback | Generic XI2 devices and valuators are still exposed; no XInput-only protocol |
| Win32 | Parsed HID Button page gamepad controls map usages 1..11 to gamepad button roles; generic HID buttons otherwise keep `NONE`; dynamic XInput adapter exposes 14 standard buttons; dynamic WinRT adapter exposes 14 standard buttons plus 4 paddles | Generic Desktop X/Y/RX/RY/Z/RZ on gamepad/joystick/multi-axis collections map to gamepad/joystick axis roles; triggers on Z/RZ for gamepad; XInput and WinRT expose bipolar sticks and unilateral triggers | XInput devices are enumerated via dynamically loaded `xinput1_4`/`xinput1_3`/`xinput9_1_0`; WinRT `Windows.Gaming.Input.Gamepad` devices are polled through dynamically loaded `combase`; both expose a RUMBLE output (WinRT maps left/right motors and leaves trigger motors idle) |
| macOS | HID button page on gamepad collections maps usages 1..11 to gamepad roles; GameController adapter exposes standard buttons | Generic Desktop X/Y/RX/RY/Z/RZ map to gamepad/joystick roles; joystick/multi-axis slider/dial/wheel map to joystick roles; GameController exposes bipolar sticks and unilateral triggers | Requires Input Monitoring for IOHID devices; GameController (`GCController`) devices are polled through a dynamic Objective-C runtime adapter; no GameController haptics/rumble |

#### HID parsing (Windows and macOS)

Windows assigns standard Raw Input mouse/keyboard reports to two aggregate
devices (`Windows Raw Mouse`, `Windows Raw Keyboard`) and parses non-standard
top-level HID collections through Windows' `HidP_*` preparsed-data APIs.  The
parser uses the HID descriptor's button and value caps, supports report IDs,
groups button arrays by `(page, link collection, report ID)`, decodes reports
with `HidP_GetUsages`/`HidP_GetUsageValue`, and suppresses duplicate
stateful values.  Hard limits bound malformed/oversized descriptors: at most
4096 button/value caps, 1024 controls, 256 button groups, and 4096 usage
values per device; descriptors exceeding those limits are rejected cleanly
rather than partially registered, and descriptors failing preparation are
skipped rather than crashing.  A HID report with `HIDP_STATUS_NULL` resets a
stateful control to zero and is ignored for relative controls.  Absolute caps
are normalized and relative caps preserve deltas.  After capture flush, the
first HID report records neutral zero baselines without emitting zero events
for absent buttons/axes; non-neutral values present in that report still
emit, and later transitions back to zero are preserved.  Windows capture flush
also consumes and discards queued `WM_INPUT` reports from the thread queue so
capture-entry work cannot accept pre-capture raw input.

macOS uses `IOHIDManager` with a matching list of Generic Desktop
pointer/mouse/keyboard/keypad/joystick/gamepad/multi-axis/system-control and
Consumer Control/Digitizer (generic, pen, touch screen, touch pad) usages.  It
enumerates input elements on each device, builds a per-device element hash
table for constant-time callback lookup, seeds initial values for non-relative
controls, emits value-callback changes, suppresses unchanged stateful
duplicates, and handles device matching/removal for hotplug.  Capture-entry
flush discards queued callbacks without updating the stateful baseline, so the
next live value still emits.  HID usages that have no trusted role remain
available through metadata/native codes; non-US `#` (`0x32`) has no role,
while `0x31` and `0x64` map to `BACKSLASH`.  Digitizer collections with contact
collections and tip/range/contact-ID elements additionally drive contact
lifecycles.  Output/feature HID elements expose LED and raw report outputs.
GameController framework controllers are polled via the Objective-C runtime
and exposed as gamepad devices.

### Contacts, gestures, text, and outputs

| Backend | Contacts | Gestures | Text | Outputs |
|---|---|---|---|---|
| evdev | Protocol-B multi-touch slots (`ABS_MT_*`) -> normalized contacts | None | None (physical roles only) | Keyboard LEDs (`EV_LED`) and force-feedback rumble (`EVIOCSFF`/`EV_FF`) |
| Wayland | libinput touch slots and tablet tool contact -> normalized contacts | Touchpad swipe, pinch, and hold phases | None (physical roles only) | Keyboard LEDs and rumble through the device's evdev node |
| X11 | XI2 2.2 touch events when the server supports 2.2 | None | XIM/XLookupString active-layout text with dead-key composition; XLookupString fallback | None |
| Win32 | HID digitizer touch/pen collections -> contacts | None | Standard raw keyboard press -> `ToUnicodeEx` active-layout text with dead-key state | Writable HID LED and output/feature report elements; XInput and WinRT left/right-motor rumble |
| macOS | Digitizer finger/pen collections -> normalized contacts | None | Active-layout `UCKeyTranslate` text with dead-key state and surrogate pairs | HID LED values and output/feature reports (no rumble) |
| fake | Test command API | Test command API | Test command API | Test command API (scalar, rumble, report) |

## Capabilities, hotplug, and state queries

| Backend | `flags` | Hotplug behavior | State query / resync | Main limitations |
|---|---|---|---|---|
| evdev | `HOTPLUG \| STATE_QUERY \| CONTACTS \| OUTPUT` | inotify device discovery and removal | Capture-entry `EVIOCGKEY/GSW/GABS` state; `SYN_DROPPED` resync | Needs `/dev/input` permission; no device grab; kernel nodes/virtual devices included; no text/gestures/feature reports |
| Wayland | `HOTPLUG \| CONTACTS \| GESTURES \| OUTPUT` | libinput device added/removed | None; no synthetic capture-entry resync | libinput 1.19+ and libudev; bus metadata only when built against libinput 1.26+; needs `/dev/input` permission; no Wayland global raw protocol; no gamepads/joysticks/text |
| X11 | `HOTPLUG \| CONTACTS \| TEXT` | XI2 hierarchy/device-change rescans; dynamic slave/floating enumeration | None | XInput2 2.1 required (touch needs 2.2); raw events are server/focus dependent; no state query, gestures, or outputs; scroll is derived from valuators/buttons; full IME is outside Tactus |
| Win32 | `HOTPLUG \| CONTACTS \| TEXT \| OUTPUT` | `WM_INPUT_DEVICE_CHANGE` triggers HID rescan; paths reconcile reissued handles | None | One Raw Input class registration per window/process conflicts with other consumers; standard mouse ignores absolute reports; raw wheel may be sub-detent; XInput and WinRT adapters are dynamic; no gestures or full IME |
| macOS | `HOTPLUG \| CONTACTS \| TEXT \| OUTPUT` | IOHIDManager device matching/removal callbacks; GameController polling | None | Input Monitoring permission required on 10.15+ (older macOS runs without that check); no gestures, rumble, or AppKit-only devices |
| fake | `HOTPLUG \| STATE_QUERY \| CONTACTS \| GESTURES \| TEXT \| OUTPUT` | Deterministic test commands | Explicit resync command | Test-only; never selected by `AUTO` |

Backend selection is fixed per handle.  `TACTUS_BACKEND_AUTO` chooses the
platform native backend on Windows/macOS; on Linux/Unix it chooses Wayland
when `WAYLAND_DISPLAY` is set and Wayland is compiled, else X11 when `DISPLAY`
is set and X11 is compiled, else evdev when compiled, then Wayland, then X11.
It never selects the fake backend and does not retry another backend after the
chosen one fails to initialize.

## Ownership, threading, and core semantics

- **Capture:** live control/axis input is accepted only while
  `tactus_set_capture(input, focused, captured)` has both arguments nonzero.
  Topology events are delivered regardless.  Entering capture flushes stale
  backend input and, when the backend advertises `STATE_QUERY`, emits current
  state with `SYNTHETIC | RESYNC`.  Leaving capture emits `SYNTHETIC` neutral
  events for valid non-neutral buttons, hats, and absolute axes in
  device/control order.  Switches and relative axes are never neutralized.
  If capture is released and re-entered before the input thread handles the
  transition, release neutralization is still emitted before the new entry's
  flush and resync.
- **Device removal:** if capture is active, neutralization precedes removal
  from snapshots and `DEVICE_REMOVED`; otherwise only removal is emitted.
  `tactus_destroy` joins the input thread and frees remaining registry
  entries without emitting `DEVICE_REMOVED` events.
- **Snapshots:** `tactus_load_devices` returns an owned deep copy (free with
  `tactus_unload_devices`); snapshot control values update when accepted input
  enters the core, before events are drained.  `tactus_find_device` and
  `tactus_find_control` return `NULL` for ID zero.
- **Snapshots and hotplug:** a device is registered before `DEVICE_ADDED` is
  published; removal unregisters it before/around `DEVICE_REMOVED` so stale
  IDs are unambiguous. Backend startup publishes `DEVICE_ADDED` only after
  initialization succeeds; a failed startup discards deferred registrations
  without emitting topology events.
- **Events:** one timestamp is shared by all controls from one report;
  per-device `frame` groups report entries and increments per submitted frame.
  Tactus never converts raw control values into actions, deadzones, or layout
  symbols.
- **Ring/overflow:** the SPSC ring holds 2048 events; 512 slots are reserved
  for topology, synthetic, and resync traffic.  Ordinary input stops being
  accepted at 1536 ordinary events and is counted by
  `tactus_dropped_count`; critical events may use the reserve and are
  dropped/counted only if all 2048 slots are full.  Reload snapshots when the
  drop count changes.
- **Threading:** create/destroy from one owner at startup/shutdown;
  `tactus_set_capture` from one controlling thread (serialize concurrent calls
  yourself); `tactus_drain` from one consumer thread; `tactus_load_devices`
  and snapshot access/free from any thread; capabilities, dropped count, and
  `tactus_now_ns` from any thread.  Destroying a handle joins the input
  thread, frees remaining registry entries without publishing removal events,
  and does not invalidate already-loaded snapshots; stop the consumer first.
- **NULL handling:** `tactus_create` returns `NULL` for allocation failure or
  an invalid/uncompiled explicit backend; `tactus_set_capture` returns `-1`
  for `NULL` and `0` otherwise; `tactus_drain` returns `0` for `NULL`/zero
  capacity; `tactus_unload_devices(NULL)` and `tactus_destroy(NULL)` are
  no-ops.

## Contacts, gestures, text, outputs, and labels

Tactus 0.3.0 exposes the previously deferred surfaces through backend-gated
capability flags:

- `TACTUS_CAP_CONTACTS` and `TACTUS_CAP_GESTURES` are advertised only by
  backends that translate native touch/gesture or digitizer contact data.
  Backends without a native gesture protocol leave gesture events disabled
  rather than guessing.  Unsupported devices are skipped cleanly.
- `TACTUS_CAP_TEXT` is advertised only where the backend translates physical
  keys through the active platform layout, including platform dead-key state
  (X11, Win32, and macOS).  Text is emitted as one Unicode scalar per
  `TACTUS_EVENT_TEXT` event, including surrogate-pair decoding on Windows and
  macOS.  Full IME candidate/composition handling cannot be owned by a
  headless raw-input transport and remains with the focused application.
  Backends without layout translation (evdev and Wayland) continue to expose
  physical roles only.
- `TACTUS_CAP_OUTPUT` is advertised only when a backend implements
  asynchronous device output operations.  `tactus_set_output` writes declared
  LED/scalar outputs, `tactus_rumble` queues force-feedback intensity/duration,
  and `tactus_send_output_report` sends declared feature/output reports with
  exact `report_size` validation.  Requests are queued to the input thread and
  are best effort; hardware/backend failures after queuing are not reported
  synchronously.  Outputs that a device or OS does not expose are absent from
  device metadata and rejected by the public API.
- `tactus_gamepad_button_label(role, layout)` is a headless display helper
  independent of backend metadata.  It returns layout-specific labels for
  standard gamepad roles (generic, Xbox, PlayStation, Nintendo) or `NULL` for
  roles/layouts without a label; applications should still compare physical
  roles for binding logic.  Arbitrary/vendor controls remain available through
  control metadata and native/HID identifiers.
- Platform adapters (Windows XInput and WinRT Gaming Input loaded dynamically,
  and macOS GameController through the Objective-C runtime) expose supported
  controllers as ordinary gamepad devices with the same generic roles.
  Windows XInput controllers expose rumble with duration emulated on the input
  thread; Windows WinRT gamepads expose left/right-motor vibration with
  duration emulated (trigger motors remain idle); macOS GameController
  controllers currently expose buttons and axes only.  AppKit-only devices
  remain outside the library.
- Per-backend runtime hardware coverage still varies with the operating
  system, drivers, permissions, and the device's native protocol; see the
  capability table above and the README known issues.

## Verification notes

The repository's automated tests exercise the core independently of hardware
through the deterministic fake backend, plus backend mapping helpers and
synthetic HID bitfield/value decoding fuzz cases.  Linux evdev has a uinput
integration test; CMake and Zig builds compile the enabled Linux backends,
install checks verify the section 3 manual pages and compile the documented
examples, and CI includes Windows and macOS compile jobs.  Real-device
verification for Windows Raw Input/HID, macOS IOHIDManager/Input Monitoring,
X11 server quirks, and desktop Wayland seats still depends on hardware and
platform sessions; issues and test reports are welcome.

### Manual verification matrix

Before a release, record the OS version, desktop/session, device model, and
result for each available row (or note that it was not tested):

| Scenario | Windows Raw Input | Linux X11 | Linux Wayland | Linux evdev | macOS IOHID |
|---|---|---|---|---|---|
| Keyboard/mouse relative motion, buttons, physical key roles | Pending hardware | Pending session | Pending session | Pending real device | Pending hardware |
| HID gamepad/joystick buttons, hats, and axes | Raw HID + dynamic XInput/WinRT adapters; pending hardware | Generic XI2 only | libinput pointer/tablet/touch; no gamepad roles | uinput gamepad/hat/axis tests; pending real device | Raw HID + GameController adapter; pending hardware |
| Media buttons / consumer controls | Pending hardware | Physical key mapping | Physical Linux mapping | Unit mapping tests only | Pending hardware |
| Touch/pen contacts and gestures | HID digitizer contacts; pending hardware | XI2 2.2 contacts; pending session | Touch/tablet contacts and swipe/pinch/hold; pending session | uinput MT/contact tests; pending real device | Digitizer contacts; pending hardware |
| Active-layout text and dead keys | Pending hardware | Pending session | Not advertised | Not advertised | Pending hardware |
| LED/rumble/report outputs | HID LED/report + XInput/WinRT rumble; pending hardware | Not advertised | Evdev-node LED/FF pending session | uinput LED/FF tests; pending real device | HID LED/report pending hardware |
| Absolute device/tablet controls where available | Pending hardware | Pending session | Tablet tool/pad pending session | uinput absolute-axis tests; pending tablet | Pending hardware |
| Hotplug add/remove | Pending hardware | Pending session | Pending session | uinput add/remove; pending real device | Pending hardware |
| Capture loss neutralization and resync | Core fake tests; pending hardware | Core fake tests; no state query | Core fake tests; no state query | Fake and uinput tests | Core fake tests; no state query |
| Permission denial and `unavailable_reason` | Pending hardware | Pending session | Pending session | Pending permission test | Pending hardware |
