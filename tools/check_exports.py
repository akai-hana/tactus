#!/usr/bin/env python3
"""Verify that a built shared library exports only the public Tactus C API.

Parses TACT_API function declarations from the public header and compares them
with the dynamic symbol table of the supplied shared library. Fails on missing
public functions or unexpected exported symbols (including internal helpers and
test hooks).

Usage: check_exports.py <include/tactus.h> <libtactus.so>
"""

from __future__ import annotations

import os
import re
import subprocess
import sys
from pathlib import Path


def public_functions(header_text: str) -> set[str]:
    text = re.sub(r"/\*.*?\*/", " ", header_text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    names = re.findall(
        r"\bTACT_API\b\s+[^;]*?\b(tact_[A-Za-z0-9_]*)\s*\(",
        text,
        flags=re.S,
    )
    return set(names)


def exported_symbols(library: Path) -> set[str]:
    if sys.platform == "darwin":
        command = ["nm", "-gU", str(library)]
    else:
        command = ["nm", "-D", "--defined-only", str(library)]
    result = subprocess.run(
        command,
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or "nm failed")
    symbols: set[str] = set()
    for line in result.stdout.splitlines():
        fields = line.split()
        if len(fields) < 2:
            continue
        # Linux: "0000000000001234 T tact_create"
        # macOS: "0000000000001234 T _tact_create" (leading underscore)
        name = fields[-1]
        if sys.platform == "darwin" and name.startswith("_"):
            name = name[1:]
        elif name.startswith("_"):
            # Linker-generated symbols such as _init/_fini on ELF.
            continue
        kind = fields[-2]
        if kind.upper() in {"T", "D", "B", "R", "W", "V"} and name:
            symbols.add(name)
    return symbols


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print(f"usage: {Path(argv[0]).name} <include/tactus.h> <library>",
              file=sys.stderr)
        return 2
    header = Path(argv[1])
    library = Path(argv[2])
    if not library.is_file():
        print(f"error: shared library not found: {library}", file=sys.stderr)
        return 2
    if header.is_dir():
        headers = sorted(header.glob("tactus*.h"))
    elif header.is_file():
        headers = sorted(header.parent.glob("tactus*.h"))
        if header not in headers:
            headers.append(header)
    else:
        headers = []
    if not headers:
        print(f"error: public headers not found: {header}", file=sys.stderr)
        return 2

    expected: set[str] = set()
    for public_header in headers:
        expected |= public_functions(public_header.read_text(encoding="utf-8"))
    if not expected:
        print("error: no TACT_API functions found in header", file=sys.stderr)
        return 2
    try:
        actual = exported_symbols(library)
    except (OSError, RuntimeError) as exc:
        print(f"error: could not inspect {library}: {exc}", file=sys.stderr)
        return 2

    missing = sorted(expected - actual)
    unexpected = sorted(actual - expected)
    if missing:
        print("FAIL: public TACT_API functions missing from shared library:")
        for name in missing:
            print(f"  - {name}")
    if unexpected:
        print("FAIL: unexpected symbols exported by shared library:")
        for name in unexpected:
            print(f"  - {name}")
    if missing or unexpected:
        return 1
    print(f"OK: shared library exports exactly {len(expected)} public "
          "TACT_API functions.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
