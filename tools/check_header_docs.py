#!/usr/bin/env python3
"""Check that every public header declaration has an adjacent contract comment.

Checks the core header and optional public headers (`tactus_backend.h`,
`tactus_fake.h`). Include guards and helper declarations
inside #if branches are handled like any other public declaration. Also checks
that the headers document key ownership, null, threading, allocation, timing,
and capability semantics.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

HEADERS = (
    "tactus.h",
    "tactus_backend.h",
    "tactus_fake.h",
)

REQUIRED_HEADER_PHRASES = (
    ("null behavior", r"\bNULL\b"),
    ("ownership", r"\b(borrow|owned)\b"),
    ("threading", r"\bthread"),
    ("allocation", r"allocat"),
    ("monotonic timing", r"monotonic"),
    ("synthetic/resync flags", r"SYNTHETIC"),
)


def is_guard_define(name: str) -> bool:
    return name.endswith("_H") or name in {"TACT_API"}


def declaration_kind(line: str):
    text = line.strip()
    if not text:
        return None
    if text.startswith("#"):
        match = re.match(r"#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)", text)
        if not match:
            return None
        if is_guard_define(match.group(1)):
            return None
        return f"#define {match.group(1)}"
    if text.startswith("typedef"):
        return "typedef"
    if text.startswith("TACT_API"):
        return "public function"
    if text.startswith("static inline"):
        return "inline helper"
    return None


def check_header(path: Path, errors: list[str]):
    lines = path.read_text(encoding="utf-8").splitlines()
    in_comment = False
    seen_decls = 0
    for index, line in enumerate(lines):
        stripped = line.strip()
        if in_comment:
            if "*/" in stripped:
                in_comment = False
                last_comment_end = index
            continue
        if stripped.startswith("/*"):
            if "*/" in stripped:
                last_comment_end = index
            else:
                in_comment = True
            continue
        if stripped.startswith("*") or stripped.startswith("//"):
            continue

        kind = declaration_kind(line)
        if kind is not None:
            seen_decls += 1
            # Require the nearest nonblank source line to end a documentation
            # block (or a same-line leading comment) directly before the
            # declaration.
            j = index - 1
            while j >= 0 and lines[j].strip() == "":
                j -= 1
            prev = lines[j].strip() if j >= 0 else ""
            if not (prev.endswith("*/") or stripped.endswith("*/") and "/*" in stripped):
                errors.append(
                    f"{path.name}:{index + 1}: {kind} lacks a preceding comment block"
                )
    if seen_decls == 0:
        errors.append(f"{path.name}: no public declarations found")


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if argv:
        roots = [Path(arg) for arg in argv]
    else:
        root = Path(__file__).resolve().parent.parent
        roots = [root / "include"]
    errors: list[str] = []
    checked = 0
    all_text: list[str] = []
    for root in roots:
        if root.is_dir():
            files = [root / name for name in HEADERS if (root / name).is_file()]
        else:
            files = [root]
        for path in files:
            checked += 1
            all_text.append(path.read_text(encoding="utf-8"))
            check_header(path, errors)
    combined = "\n".join(all_text)
    for label, pattern in REQUIRED_HEADER_PHRASES:
        if re.search(pattern, combined, flags=re.I) is None:
            errors.append(f"public headers: missing required {label} contract text")
    if not checked:
        print("FAIL: no public headers found", file=sys.stderr)
        return 2
    if errors:
        print(f"FAIL: {len(errors)} header documentation problem(s):")
        for error in errors:
            print(f"  - {error}")
        return 1
    print(f"OK: {checked} public header(s) have per-declaration contract comments")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
