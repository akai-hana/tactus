#!/usr/bin/env python3
"""Check the README backend capability matrix against backend source flags.

The public enum is the normative capability vocabulary. Each backend's
`tact_backend_ops` descriptor, however, is part of the public contract too;
this check keeps the human-readable matrix, documented feature flags, and
compiled descriptors from drifting independently.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

COLUMNS = (
    ("Hotplug", "TACT_FEATURE_HOTPLUG"),
    ("State query", "TACT_FEATURE_STATE_QUERY"),
    ("Contacts", "TACT_FEATURE_CONTACTS"),
    ("Gestures", "TACT_FEATURE_GESTURES"),
    ("Text", "TACT_FEATURE_TEXT"),
    ("Output", "TACT_FEATURE_OUTPUT"),
    ("Frame grouping", "TACT_FEATURE_FRAME_GROUPING"),
    ("Gamepad", "TACT_FEATURE_GAMEPAD"),
    ("Active-layout text", "TACT_FEATURE_ACTIVE_LAYOUT_TEXT"),
    ("LED", "TACT_FEATURE_OUTPUT_LED"),
    ("Rumble", "TACT_FEATURE_OUTPUT_RUMBLE"),
    ("Report", "TACT_FEATURE_OUTPUT_REPORT"),
)

SOURCES = {
    "TACT_BACKEND_EVDEV": "src/tactus_evdev.c",
    "TACT_BACKEND_WAYLAND": "src/tactus_wayland.c",
    "TACT_BACKEND_X11_XI2": "src/tactus_x11.c",
    "TACT_BACKEND_WIN32": "src/tactus_win32.c",
    "TACT_BACKEND_MACOS_HID": "src/tactus_macos.c",
    "TACT_BACKEND_FAKE": "src/tactus_fake.c",
}


def parse_flags(text: str) -> set[str]:
    # Expand legacy aliases to their normative feature names.
    return set(re.findall(r"TACT_(?:FEATURE|CAP)_[A-Z_]+", text))


def source_features(root: Path, rel: str) -> set[str]:
    text = (root / rel).read_text(encoding="utf-8")
    marker = "const tactus_backend_ops tactus_"
    pos = text.find(marker)
    if pos < 0:
        marker = "const tact_backend_ops tactus_"
        pos = text.find(marker)
    if pos < 0:
        raise ValueError(f"{rel}: backend ops descriptor not found")
    body = text[pos:]
    match = re.search(r"\.flags\s*=(.*?)(?:,\s*\.\w+\s*=|\n\};)", body, re.S)
    if not match:
        raise ValueError(f"{rel}: flags initializer not found")
    names = parse_flags(match.group(1))
    alias = {
        "TACT_CAP_HOTPLUG": "TACT_FEATURE_HOTPLUG",
        "TACT_CAP_STATE_QUERY": "TACT_FEATURE_STATE_QUERY",
        "TACT_CAP_CONTACTS": "TACT_FEATURE_CONTACTS",
        "TACT_CAP_GESTURES": "TACT_FEATURE_GESTURES",
        "TACT_CAP_TEXT": "TACT_FEATURE_TEXT",
        "TACT_CAP_OUTPUT": "TACT_FEATURE_OUTPUT",
    }
    return {alias.get(name, name) for name in names}


def readme_matrix(root: Path) -> dict[str, set[str]]:
    text = (root / "README.md").read_text(encoding="utf-8")
    rows: dict[str, set[str]] = {}
    for line in text.splitlines():
        match = re.match(r"^\|\s*`(TACT_BACKEND_[A-Z0-9_]+)`\s*\|(.+)\|\s*$", line)
        if not match:
            continue
        cells = [cell.strip() for cell in match.group(2).split("|")]
        if len(cells) != len(COLUMNS):
            raise ValueError(f"README matrix row {match.group(1)} has {len(cells)} columns")
        enabled = set()
        for cell, (_, feature) in zip(cells, COLUMNS):
            if cell.lower() in {"yes", "y", "✓", "—", "-", "no"}:
                if cell.lower() in {"yes", "y", "✓"}:
                    enabled.add(feature)
            else:
                raise ValueError(f"unexpected matrix cell {cell!r} for {match.group(1)}")
        rows[match.group(1)] = enabled
    return rows


def main(argv: list[str]) -> int:
    root = Path(argv[1]) if len(argv) > 1 else Path(__file__).resolve().parent.parent
    matrix = readme_matrix(root)
    errors = []
    for selector, rel in SOURCES.items():
        if selector not in matrix:
            errors.append(f"README capability matrix missing row {selector}")
            continue
        actual = source_features(root, rel)
        documented = matrix[selector]
        if actual != documented:
            errors.append(
                f"{selector}: README says {sorted(documented)}, {rel} says {sorted(actual)}"
            )
        # Output aggregate is implied by any structured output feature.
        if actual & {"TACT_FEATURE_OUTPUT_LED", "TACT_FEATURE_OUTPUT_RUMBLE",
                     "TACT_FEATURE_OUTPUT_REPORT"}:
            if "TACT_FEATURE_OUTPUT" not in actual:
                errors.append(f"{selector}: output subfeatures set without TACT_FEATURE_OUTPUT")
    if errors:
        print("FAIL: README capability matrix drift:")
        for error in errors:
            print(f"  - {error}")
        return 1
    print(f"OK: README capability matrix matches {len(SOURCES)} backend descriptors")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
