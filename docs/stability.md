# Versioning, API/ABI stability, and release policy

Tactus uses semantic versioning (`MAJOR.MINOR.PATCH`) for the library and its
public C interface.

## What counts as the public interface

The public interface is the set of declarations in `include/tactus.h` and the
identifiers documented by the section 3 manual pages:

- public functions declared with `TACT_API`;
- public types, structs, unions, enums, and enum constants;
- public macros such as version constants, capability bits, control/event
  flags, and `TACT_AXIS_FULL_SCALE`.

Everything in `src/` that is not declared in `include/tactus.h` — including
`tactus_*` internal helpers, backend vtables, fake-backend test helpers, ring
and core functions, platform mapping tables, and test clock hooks — is
private implementation detail and may change without notice. Source builds
must not expose those internals as shared-library ABI. The production shared
library is built with hidden symbol visibility and exports only the public
`TACT_API` functions; `tools/check_exports.py` enforces that allowlist in
shared-build tests.

## Version 1.x compatibility promise

1.0.0 is the first release with an immutable API and ABI promise. For every
1.x release (`1.y.z`):

- **Functions:** existing public functions keep their names, signatures,
  calling convention, and documented behavior. New functions may be added in
  minor releases. No public function is removed or incompatibly changed before
  2.0.0.
- **Enums and constants:** every public enumerator and public macro retains
  its numeric value. New enum constants use unused explicit values; bit flags
  use new bits so consumers can ignore flags they do not know. Existing values
  are never renumbered, reused, or removed.
- **Structs and unions:** existing public struct/union sizes, field order,
  field types, and alignment stay unchanged across 1.x. Fields are not added,
  removed, or reordered because callers allocate and inspect these value
  types directly. New data uses new types, new event helpers/functions, or
  waits for a major version.
- **Binary artifacts:** on Unix, shared libraries use `SOVERSION` 1 for the
  1.x line (`libtactus.so.1`); the CMake package advertises compatibility
  within major version 1. Windows DLL import libraries keep the same public
  C names. The installed header remains `<tactus.h>` and the package/library
  name remains `tactus`.
- **Behavior:** bug fixes may narrow undefined/error behavior, but documented
  success/error contracts, ownership rules, event encodings, and thread-safety
  rules remain compatible. New capabilities are advertised through
  `tact_capabilities.flags` and new backend/event values rather than silently
  changing existing meanings.
- **Deprecation:** deprecated 1.x declarations remain available and working
  through the 1.x line. Removal happens only in a new major release.

A major version bump (2.0.0) is required for removing or renaming public
declarations, changing public signatures/layouts/numeric constants, or making
an incompatible semantic change.

## Version locations and release checklist

A release keeps the version consistent in:

- `include/tactus.h` (`TACT_VERSION_MAJOR`, `MINOR`, `PATCH`, `STRING`);
- `CMakeLists.txt` (`project(tactus VERSION ...)`);
- `build.zig.zon` (`.version`);
- `man/tact.3` and the section 3 page `.TH` version strings;
- version assertions in `tests/test_tactus.c` and
  `tests/tactus_zig_test.zig`.

Before tagging a release such as `v1.0.0`:

1. Run the CMake static and shared builds, CTest, sanitizer jobs, Zig tests,
   install/consumer smoke, man coverage/lint, and the shared-library export
   allowlist check.
2. Verify that the version locations above agree.
3. Confirm the public API additions/removals match the compatibility promise
   and that any new public identifiers have man-page coverage.
4. Record tested platform/session/device results in the verification matrix in
   `docs/generic-input.md` where available; do not claim hardware validation
   that was not performed.
5. Tag the verified commit (annotated tag) and create the release from that
   tag. A changelog is not required for pre-1.0 history; release notes can be
   added starting with 1.0 and later releases.

## Platform support and verification status

The API/ABI compatibility promise applies to every backend that is compiled
into a release. Runtime verification is currently uneven:

- **Linux evdev:** core, fake-backend, mapping, and uinput integration tests
  run automatically in CI. Real-device validation is still encouraged.
- **Linux X11 and Wayland:** compile in CI with mapping/unit tests; desktop
  session and seat/device behavior still needs manual verification on real
  hardware.
- **Windows and macOS:** CI compiles static and shared builds and runs the
  portable core/mapping tests. Platform backend hardware paths (Raw Input/HID/
  XInput/WinRT, IOHIDManager/GameController, permissions, and session
  behavior) still need manual hardware verification.

The manual verification matrix in `docs/generic-input.md` is the record for
platform testing. Until a row is exercised on real hardware, treat that
backend/session combination as supported by design and compilation/testing but
not hardware-certified. Bug reports and test results for those backends are
welcome and should be addressed before claiming full platform coverage in a
future release.
