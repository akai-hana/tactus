# Security policy

## Supported versions

Security fixes are provided for the current 1.x release line. The 1.0 series
is the first release covered by this policy; pre-1.0 versions are unsupported.

## Reporting a vulnerability

Please report security issues privately through GitHub's private
vulnerability reporting:

1. Open the repository's **Security** tab.
2. Select **Report a vulnerability** (or use
   <https://github.com/akai-hana/tactus/security/advisories/new>).
3. Include the affected version/commit, operating system and backend, a
   description of the impact, and reproduction steps or a proof of concept if
   available.

Please do not disclose the issue publicly in an issue, pull request, or
discussion until a fix or mitigation has been coordinated.

Useful details to include:

- Tactus version (`TACT_VERSION_STRING`) and whether the build is static or
  shared;
- OS/desktop session and backend (evdev, Wayland/libinput, X11, Win32, macOS);
- device or HID descriptor/report that triggers the problem, if relevant;
- whether the issue is memory corruption/crash, out-of-bounds access, hang,
  path/permission handling, or another security-relevant failure.

Security-relevant areas include parsing untrusted device-input data or HID
descriptors, device/event metadata allocation and lifetime handling, file
descriptor/path handling, integer/overflow handling in normalization, and
threading races that can corrupt memory.

This is a small volunteer-maintained project, so response times are best
effort. Confirmed reports will be fixed and, where appropriate, documented in
the release notes after coordinated disclosure.
