# Tactus Low-Latency Timestamp, Ordering, and 8 kHz Input Plan

Status: **implemented for 1.1.0; hardware validation pending**. This document
is the Tactus-specific plan for making input acquisition and timing as close to
the OS/hardware source as possible while remaining cross-platform and
ABI-compatible with the 1.x line.

Implementation notes:

- Public structs and signatures remain 1.x-compatible; the version is 1.1.0.
  Timestamp provenance, sequence numbers, statistics, backend diagnostics, and
  ordered/preferred creation are exposed through additive APIs.
- The shared checked conversion layer, per-event metadata side-channel,
  all-backend native timestamp paths, fallback selection, ring telemetry, and
  synthetic 8 kHz stress coverage are implemented. Unit and integration tests
  run on Linux; Windows/macOS compilation and hardware validation remain under
  the existing platform note.
- Frame-packed ring storage was evaluated and deferred for 1.1: the per-event
  ring retains existing reserve/ordering/drain semantics, provides exact
  ordinary/critical drop accounting, and meets the synthetic 8 kHz stream
  without coalescing. Revisit frame packing only if real-hardware benchmarks
  show a need; no hardware claim is made yet.
- Per `README.md`, real 8 kHz mouse/keyboard hardware latency and drop-rate
  testing remains explicitly pending.

Related application-side work lives in `~/git/polychroma/PLAN.md`. Tactus owns
acquisition, native timestamp capture, event ordering, the SPSC ring, and
backend selection/fallback. Polychroma owns simulation ticks, snapshots,
rendering, and audio integration.

---

## 1. Goals and non-goals

### Goals

- Use the best timestamp the operating system/backend can provide for every
  event, rather than stamping everything when userspace finally handles it.
- Keep all timestamps in a single monotonic nanosecond clock domain shared
  with `tact_now_ns()`.
- Preserve report boundaries and control order, make ordering rules explicit,
  and avoid timestamp rounding/reordering bugs.
- Expose the timestamp source and receipt time so applications can distinguish
  hardware/kernel time from X11/Win32 receipt time.
- Sustain 8 kHz mice and keyboards (and multi-device bursts) with no avoidable
  per-event overhead, bounded memory, and visible overflow telemetry.
- Prefer specialized low-latency backends on each platform and fall back in a
  predictable order when a backend is unavailable or fails to initialize.
- Keep the public 1.x ABI stable: no changes to existing public struct layouts
  or existing field types; new functions, types, flags, and enum constants are
  allowed. Any semantic change to existing `timestamp_ns` behavior must be
  explicitly documented and released as a minor behavior change.

### Non-goals

- Making input delivery faster than the OS/driver delivers reports; Tactus
  cannot create hardware reports or remove kernel/USB/compositor latency.
- Guaranteeing that user-space can observe the exact sensor/ADC timestamp.
  On most platforms the kernel/OS timestamp is the best available boundary.
- Forcing 8 kHz polling by timer. Acquisition remains event-driven; device
  report rate remains a hardware/driver property.
- Removing the need for a simulation clock in applications. Tactus can deliver
  precise event timestamps, but an application decides whether to use a fixed
  tick, a shorter tick, or an event-driven path.

---

## 2. Current state (baseline to preserve or fix)

- Dedicated input thread blocks in each backend's OS wait (`poll()` on X11,
  evdev, and Wayland; Win32 raw-input message loop; macOS IOHIDManager), not
  in a fixed-rate poll loop.
- Lock-free SPSC ring: 2048 slots; 1536 ordinary limit and 512 reserved slots
  for topology, synthetic, resync, and other critical traffic. Ordinary pushes
  are rejected when the ordinary region is full; critical pushes may use the
  reserve. `tact_dropped_count()` is cumulative.
- `tact_now_ns()` uses `CLOCK_MONOTONIC`.
- `tactus_core_submit_frame()` stamps `tact_now_ns()` when a frame's
  `timestamp_ns` argument is zero. Most backends currently pass zero, so
  `timestamp_ns` is generally handling/receipt time, not native event time.
- `src/tactus_evdev.c` ignores `struct input_event.time` and does not set
  `EVIOCSCLOCKID`.
- `src/tactus_wayland.c` uses libinput timestamps for touch/tablet/gesture
  paths only; pointer/keyboard/other paths still rely on processing time.
- `src/tactus_x11.c` uses processing time; X11 event time is ignored.
- `src/tactus_win32.c` stamps receipt time; `RAWINPUT` has no hardware
  timestamp.
- `src/tactus_macos.c` uses `IOHIDEvent` timestamps for HID events and a
  receipt-time fallback for the GameController adapter path.
- `TACT_BACKEND_AUTO` currently selects one backend by environment/compiled
  availability and does not retry another backend if the selected one fails
  to initialize.
- README documents `timestamp_ns` as handling time and explicitly notes the
  1.0 hardware-test limitations. The README NOTE must also state that real
  8 kHz hardware testing is pending.

---

## 3. Timestamp contract and public API

### 3.1 Normative timestamp contract

For every event:

1. `timestamp_ns` is monotonic nanoseconds on the same clock as `tact_now_ns()`.
2. The source priority is:
   - `HARDWARE`/device-provided event timestamp where the OS exposes it;
   - `KERNEL` (evdev `input_event.time`, libinput microsecond time, macOS
     IOHIDEvent time);
   - `OS_SERVER` (only if a usable monotonic/server timestamp can be mapped
     without ambiguity);
   - `RECEIPT` (userspace call to `tact_now_ns()` at message handling).
3. Timestamps are non-decreasing per device/frame within a backend where the
   native source is monotonic. Report order from one device is never reordered
   by timestamp conversion or rounding.
4. Events from one OS report share the same timestamp and frame number.
5. Events are drained in enqueue order. If timestamps tie, enqueue order is
   the tie-breaker. Applications that sort across devices must preserve that
   stable order.
6. All clocks are converted through one shared helper with checked arithmetic;
   conversion must not introduce backwards jumps or lose fractional
   microseconds.

### 3.2 Preserve 1.x ABI, expose provenance

Because public `tact_event` layout and fields are ABI-frozen in 1.x, add a
side-channel rather than changing `tact_event`:

- New public time metadata type, for example:
  ```c
  typedef enum tact_timestamp_source {
      TACT_TIMESTAMP_RECEIPT = 0,
      TACT_TIMESTAMP_OS_SERVER = 1,
      TACT_TIMESTAMP_KERNEL = 2,
      TACT_TIMESTAMP_HARDWARE = 3
  } tact_timestamp_source;

  typedef struct tact_event_time {
      uint64_t event_ns;       /* same clock as tact_now_ns() */
      uint64_t receipt_ns;     /* when Tactus accepted the event */
      uint32_t source;         /* tact_timestamp_source */
      uint32_t resolution_ns;  /* best-known native granularity, 0 unknown */
      uint64_t sequence;       /* global enqueue sequence for stable ordering */
  } tact_event_time;
  ```
- Add a drain variant, e.g. `tact_drain_timed(tact *, tact_event *, tact_event_time *, size_t)`
  (or `tact_drain_ex` with a small descriptor), returning the same event count
  and filling parallel metadata. Keep `tact_drain()` unchanged in signature.
- Define the existing `tact_event.timestamp_ns` to carry the best available
  event time (`event_ns`) and document the change from “handling time” to
  “event time, or receipt time when no earlier source exists.” This is a
  semantics improvement, not a struct layout change; call it out in release
  notes and man page.
- Add a compact stats query (new function) exposing at least:
  dropped ordinary events, dropped critical events, ring high-water mark,
  enqueue attempt/drop counts, and last/current timestamp source. Keep
  `tact_dropped_count()` behavior for compatibility.
- Add capability/flag information for timestamp quality where useful without
  changing existing `tact_capabilities` layout: new `TACT_CAP_*` flags or a new
  query function `tact_backend_info()` that returns a stable snapshot.
- Update Zig bindings and tests for every new API.

If adding a drain variant is too invasive for the first release, the minimum
shippable milestone is: use native timestamps in `timestamp_ns`, document the
source per backend, and add the metadata API in the same minor release. Do not
silently claim hardware timestamps when only receipt time is available.

### 3.3 Timestamp validation

- Unit-test timeval/usec/mach-tick conversion, rounding, overflow, and clock
  domain alignment with `tact_now_ns()`.
- Test that all events in one frame get the same timestamp/frame number and
  that order is preserved when timestamps tie.
- Add fake-backend injection tests for delayed batch delivery and out-of-order
  device arrival; verify stable ordering and that source metadata is correct.
- Verify `tact_drain_timed()` returns parallel metadata in the same order as
  `tact_drain()` and never allocates.

---

## 4. Per-backend implementation

### 4.1 Linux evdev (highest-priority Linux backend)

Tasks:

1. At device open, set the event clock explicitly with
   `ioctl(fd, EVIOCSCLOCKID, &CLOCK_MONOTONIC)` (fall back safely if the kernel
   rejects it, and record that fallback in backend diagnostics).
2. Store each report's `struct input_event.time` from the kernel; on
   `SYN_REPORT`, submit the accumulated frame using that report timestamp
   instead of `0`. If a frame has multiple events with different kernel times,
   use the report time and retain per-event order; do not let a later event
   rewrite an earlier event's timestamp.
3. Ensure `SYN_DROPPED` resync, state-query synthetic events, and capture
   resync use `RECEIPT`/synthetic timestamp source correctly and are marked
   synthetic/resync as today.
4. Pass both native event time and `tact_now_ns()` receipt time into the new
   metadata path; preserve the current zero-allocation hot path.
5. Verify the kernel clock and `tact_now_ns()` are directly comparable;
   document that evdev timestamps are kernel input-core timestamps (close to,
   but not identical to, sensor/USB hardware time).

Acceptance tests:

- Existing `test_tactus` and `test_uinput` pass.
- New uinput test verifies events submitted by the kernel have timestamps in
  the same domain, non-decreasing, and not all collapsed to processing time.
- Synthetic helper tests cover `EVIOCSCLOCKID` failure fallback.
- Benchmark shows no material regression at 1 kHz/8 kHz synthetic drain rates.

### 4.2 Linux Wayland / libinput

Tasks:

1. For every libinput event type (pointer motion/button/scroll, keyboard,
   touch, tablet, gesture, switch), call the appropriate
   `libinput_event_*_get_time_usec()` and convert microseconds to nanoseconds.
2. Use that timestamp for the frame submitted to the core; ensure one report's
   events share the same timestamp.
3. Keep receipt time in metadata. Verify libinput timestamps use the same
   monotonic clock as `tact_now_ns()` (convert/validate if a platform offset is
   ever required).
4. Keep tap/gesture handling unchanged; ensure synthetic resync events use
   receipt time and are flagged.

Acceptance tests:

- Unit tests around the libinput event-to-frame timestamp helper.
- If a nested Wayland session is available, run a smoke test and check
  timestamps/source; otherwise document as pending environment validation.

### 4.3 Linux X11 / XI2

Reality: raw XI2 events do not provide sub-millisecond hardware timestamps.
X server event `time` is a coarse millisecond server timestamp and is not the
same monotonic clock as `tact_now_ns()`; mapping it to local monotonic time is
ambiguous.

Tasks:

1. Keep X11 as a compatibility/fallback backend for desktop sessions.
2. Use receipt time with `TACT_TIMESTAMP_RECEIPT` for raw events; do not
   pretend X11 timestamps are hardware time. Optionally expose the raw X server
   timestamp in metadata if a stable mapping is added later, clearly tagged
   `OS_SERVER`.
3. Document clearly that sub-millisecond/hardware timestamp accuracy on Linux
   requires evdev or Wayland/libinput, not X11.
4. Add a startup diagnostic/readme note telling applications to select the
   evdev backend explicitly when they need the best Linux timing and have
   permission.

Acceptance tests:

- Existing X11 mapping tests pass; receipt source and ordering verified with
  fake X event helpers. Runtime X11 smoke test remains in the backend matrix.

### 4.4 Windows Raw Input

Reality: `RAWINPUT` has no timestamp field. Standard raw input can only be
timestamped when the message is dispatched/received.

Tasks:

1. Capture `QueryPerformanceCounter`/`QueryPerformanceFrequency` as early as
   possible in the raw-input message path and convert to monotonic ns.
2. Record source `RECEIPT` with high-resolution resolution metadata; avoid
   calling a slower clock conversion in the per-event loop if a cached
   frequency/timebase is available.
3. Check whether any HID-specific timestamp path is available for devices
   where Windows exposes it; only use it if it shares a convertible monotonic
   domain and mark the source `HARDWARE`/`KERNEL`.
4. Keep frame grouping and ordering; do not stall the message loop for
   timestamp conversion.

Acceptance tests:

- Pure conversion/ordering tests; CI compilation; hardware timestamp smoke
  test on Windows remains pending under the existing platform note.

### 4.5 macOS IOHIDManager

Current state: `IOHIDEvent` timestamps are converted through
`macos_value_timestamp()` and the HID path already supplies native time.

Tasks:

1. Verify all HID event paths use `IOHIDEvent` timestamp conversion and that
   the result is in the same monotonic domain as `tact_now_ns()`.
2. Keep the GameController adapter fallback as receipt time with an explicit
   metadata source; do not present it as hardware time.
3. Add tests for mach-timebase conversion precision and rounding.

### 4.6 Fake backend and backend-independent core

- Extend the fake backend/test hooks to supply explicit event timestamps and
  receipt timestamps independently, including out-of-order delivery.
- Add core tests for stable ordering, timestamp ties, sequence numbers, frame
  grouping, clock conversion failures, and metadata/event parallel drain.
- Ensure all core code remains allocation-free on the hot path and passes
  sanitizer/fuzz targets.

---

## 5. Ordering and ring architecture for 8 kHz input

### 5.1 Why the current ring is not the bottleneck

At 8 kHz, a dual-axis mouse produces roughly 16,000 control events/second.
The 1536 ordinary slots therefore absorb about 96 ms of completely stalled
consumption, while a consumer draining every 1 ms normally holds only about
16 events. The ring’s capacity is not a normal-operation limitation; stalls,
handler latency, and per-entry overhead matter more.

### 5.2 Planned improvements

1. **Frame-packed internal ring (evaluate, then implement if benchmarked).**
   Store one compact report/frame record containing its entries (`control_id`,
   `value`, `flags`, etc.) plus one timestamp, rather than one ring slot per
   control. On drain, expand to the existing `tact_event` API. Benefits:
   fewer atomics/ring head updates, smaller cache footprint for multi-axis
   reports, atomic report grouping, and lower 8 kHz overhead. Keep a fixed
   inline entry capacity for common mouse/keyboard reports with a safe
   fallback for unusually large reports.
2. **Preserve reserve semantics.** Keep the 512-slot reserve (or an equivalent
   frame-aware reservation) for topology/synthetic/resync traffic so a burst
   of ordinary 8 kHz motion can never evict state-restoration events.
3. **Telemetry.** Add high-water mark, ordinary/critical drop counters,
   current occupancy snapshot, and timestamp-source counts via the new stats
   API. Existing `tact_dropped_count()` stays compatible.
4. **Do not coalesce.** Never merge repeated motion/axis events into one
   synthetic delta; that destroys real timing and order and is unacceptable
   for a low-latency application. Frame packing is not coalescing.
5. **Consumer contract.** Keep `tact_drain` non-blocking and allocation-free;
   document that consumers should drain in batches until empty and avoid
   blocking the input thread. Add an optional notification/wake hook only if
   an application needs event-driven simulation; it must not add default
   wakeups or syscalls per event.
6. **Pause/capture gating.** Verify that capture loss/inactivation stops
   ordinary live input at the producer and never lets a long paused/background
   period fill the ring; test rapid capture re-entry and synthetic release.
7. **Stress coverage.** Add deterministic tests that inject 8 kHz-equivalent
   event streams and bursts from multiple virtual devices, measure ring
   occupancy/drop behavior, and run throughput benchmarks. Real 8 kHz hardware
   testing is explicitly pending and noted in README.

Acceptance targets:

- 8 kHz dual-axis synthetic stream processed with zero ordinary drops when
  consumer drains at 1 ms intervals under normal scheduling.
- Under forced consumer stalls, overflow is counted accurately, critical
  reserve behavior remains intact, and no partial/corrupt frames are drained.
- No hot-path allocations; sanitizer/fuzz suites pass.

---

## 6. Backend selection, specialization, and fallback

### 6.1 Policy

Use the best specialized backend available, then fall back cleanly:

- **Linux:** explicit preference order for low latency:
  1. `EVDEV` when the process can open the needed `/dev/input/event*` devices
     and the application wants direct hardware/kernel timing;
  2. `WAYLAND` (libinput) on Wayland sessions when evdev is unavailable or not
     requested;
  3. `X11_XI2` on X11 sessions as the compatibility backend;
  4. `NONE` with an explanatory `unavailable_reason` if all fail (application
     falls back to its own input path).
- **Windows:** `WIN32` Raw Input; no alternate backend required in Tactus.
- **macOS:** `MACOS_HID` IOHIDManager; GameController adapter remains part of
  that backend where applicable.

Compositor/session semantics still matter: on desktop Wayland/X11, direct
evdev may require udev permissions and must respect focus/capture gating; do
not silently grab devices. Provide an explicit way for the application to
request `EVDEV` and fall back to the session backend if permission is denied.

### 6.2 API and implementation tasks

1. Keep `tact_create(explicit_backend)` strict for callers that explicitly
   require one backend (or document if it still reports `NONE` on failure).
2. Make `TACT_BACKEND_AUTO` attempt candidates in policy order and try the
   next candidate if initialization fails; report the chosen backend, any
   fallback attempts/reasons, and timestamp source in backend info/diagnostics.
3. Add an ABI-compatible preference API if needed (e.g.
   `tact_create_preferred(candidates, count)` or a policy struct) so apps can
   request “evdev preferred, then Wayland, then X11” without changing
   `tact_create`'s ABI.
4. Keep the core backend-independent: timestamp helper, frame submission,
   ordering, ring, and stats must not contain platform-specific assumptions.
5. Add tests that simulate missing/failed preferred backends and verify
   deterministic fallback order and error reporting.

### 6.3 Documentation

- README backend table must state each backend’s timestamp source, latency
  characteristics, and limitations (especially X11 and Win32).
- README NOTE adds: **real 8 kHz mouse/keyboard hardware latency and drop-rate
  testing is pending** alongside the existing Windows/macOS hardware note.
- Man page documents the timestamp contract, new APIs, source metadata, and
  backend selection/fallback.
- Update Zig bindings and add examples/tests for `tact_drain_timed()` and
  backend preference.

---

## 7. Validation, release, and acceptance

### Phase 0 — Baseline and measurement

- Add/extend benchmarks for per-event enqueue/drain cost, frame grouping,
  ring high-water/drop counts, and 1 kHz vs 8 kHz synthetic producers.
- Capture baseline on Linux (x11-xinput2, evdev/uinput, Wayland if available),
  CI compile coverage for Windows/macOS.
- Document baseline `timestamp_ns` semantics.

### Phase 1 — Timestamp core + evdev + Wayland

- Implement shared time conversion, provenance metadata, `tact_drain_timed`
  and stats APIs, bindings/tests.
- Evdev: `EVIOCSCLOCKID(CLOCK_MONOTONIC)`, kernel `input_event.time`, uinput
  tests, fallback behavior.
- Wayland: all libinput event types use native timestamps.
- Update README/man with new contract and limitations.

### Phase 2 — Windows/macOS verification and selection/fallback

- Win32 QPC receipt timestamp + provenance; macOS conversion verification and
  GameController fallback labeling.
- Implement AUTO/preferred backend fallback and diagnostics.
- Fake-backend tests for fallback and timestamp source truthfulness.

### Phase 3 — Ring/frame architecture and 8 kHz stress

- Benchmark frame-packed ring versus per-event ring; implement only if it
  reduces overhead or improves grouping without regressing API semantics.
- Add full stats/telemetry and pause/capture/overflow tests; run sanitizers,
  fuzzers, and synthetic 8 kHz stress.
- Document that real 8 kHz hardware validation remains pending.

### Phase 4 — Release gate

- All C/Zig tests, sanitizer/fuzz/benchmark targets, install smoke tests, and
  man/README checks pass.
- ABI check confirms no public struct layout/field changes; new symbols/flags
  documented.
- Release notes explicitly state timestamp semantic change, source per
  backend, fallback policy, and pending hardware validation.
- No claim of hardware-grade timestamps on X11/Win32 beyond what is actually
  available.

---

## 8. Deliverables checklist

- [x] Shared monotonic timestamp conversion + frame timestamp propagation.
- [x] `tact_event` metadata side-channel/gated API and provenance source.
- [x] Evdev kernel timestamps with `EVIOCSCLOCKID` + uinput/unit tests.
- [x] Wayland/libinput timestamps for all event types (unit/helper coverage;
      live Wayland session smoke validation remains environment-dependent).
- [x] X11 and Win32 documented receipt-time limits; macOS HID conversion
      verified by helper coverage, with Windows/macOS hardware validation
      pending under the existing platform note.
- [x] Stable ordering contract + out-of-order/tie tests.
- [x] Ring high-water/drop telemetry and synthetic 8 kHz stress/bench.
- [x] Frame-packed ring evaluated and deferred for 1.1 with rationale above;
      benchmark against real 8 kHz hardware remains pending.
- [x] Preferred backend policy with ordered fallback and diagnostics.
- [x] README NOTE updated with pending real 8 kHz hardware testing.
- [x] README/man/ABI release notes and Zig binding updates.
