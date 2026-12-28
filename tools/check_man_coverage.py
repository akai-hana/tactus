#!/usr/bin/env python3
"""Check man-page coverage of the public Tactus C API.

Extracts public identifiers (macros, enum constants, enum/struct type names,
struct fields, and functions/helpers) from include/tactus.h and verifies that
each one appears as a whole token in at least one shipped man/*.3 page.
Also fails on known legacy 0.1 symbols and unresolved SEE ALSO section-3
references, and verifies that every shipped man page has a NAME section.

With no arguments, checks all public headers in the repository include
directory and the man directory.  Alternatively pass an explicit header path
(or directory) and a man-page directory; when a tactus.h path is supplied,
sibling public headers in the same directory are included automatically.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

# Symbols removed in 0.2.0.  They must not creep back into the man pages.
LEGACY_IDENTIFIERS = (
    "TACTUS_EVENT_KEY",
    "TACTUS_EVENT_MOUSE_BUTTON",
    "TACTUS_EVENT_MOUSE_MOTION",
    "TACTUS_EVENT_WHEEL",
    "TACTUS_CAP_MOUSE",
    "TACTUS_CAP_KEYBOARD",
    "TACTUS_CAP_WHEEL",
    "TACTUS_CAP_RAW_MOTION",
    "tactus_event_is_down",
    "tactus_event_is_up",
    "tactus_key",
    "tactus_key_name",
    "tactus_keycode",
)

IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    return text


def unique_in_order(items):
    seen = set()
    result = []
    for item in items:
        if item not in seen:
            seen.add(item)
            result.append(item)
    return result


def extract_public_identifiers(header_text: str):
    text = strip_comments(header_text)
    identifiers = []

    # Public object-like macros (exclude include guards).
    for match in re.finditer(r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)",
                             text, flags=re.M):
        name = match.group(1)
        if not name.endswith("_H"):
            identifiers.append(name)

    # All tact/tact_* spellings: typedefs, functions, helpers, tags.
    identifiers.extend(
        re.findall(r"\btact(?:_[A-Za-z0-9_]+)?\b", text)
    )

    # Typedef enum/struct declarations, their tags/aliases, enumerators, fields.
    decl_re = re.compile(
        r"typedef\s+(enum|struct)\s+([A-Za-z_][A-Za-z0-9_]*)?\s*"
        r"\{(.*?)\}\s*([A-Za-z_][A-Za-z0-9_]*)?\s*;",
        flags=re.S,
    )
    for kind, tag, body, alias in decl_re.findall(text):
        if tag:
            identifiers.append(tag)
        if alias:
            identifiers.append(alias)
        if kind == "enum":
            for part in body.split(","):
                part = part.strip()
                if not part:
                    continue
                match = re.match(r"([A-Za-z_][A-Za-z0-9_]*)", part)
                if match:
                    identifiers.append(match.group(1))
        else:
            for field in body.split(";"):
                field = field.strip()
                if not field:
                    continue
                # Drop any array suffix and take the declarator identifier.
                field = re.sub(r"\[[^\]]*\]\s*$", "", field).strip()
                match = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*$", field)
                if match:
                    identifiers.append(match.group(1))

    # Opaque forward declarations such as: typedef struct tactus tactus;
    for tag, alias in re.findall(
        r"typedef\s+(?:enum|struct)\s+([A-Za-z_][A-Za-z0-9_]*)\s+"
        r"([A-Za-z_][A-Za-z0-9_]*)\s*;",
        text,
    ):
        identifiers.extend((tag, alias))

    return unique_in_order(identifiers)


def contains_token(text: str, identifier: str) -> bool:
    return re.search(
        r"(?<![A-Za-z0-9_])" + re.escape(identifier) + r"(?![A-Za-z0-9_])",
        text,
    ) is not None


def extract_see_also(text: str):
    refs = []
    match = re.search(r"^\.Sh\s+SEE ALSO\s*$(.*?)(?=^\.Sh\s+|\Z)",
                      text, flags=re.S | re.M)
    if not match:
        return refs
    body = match.group(1)
    for name in re.findall(r"^\.Xr\s+([A-Za-z_][A-Za-z0-9_]*)\s+3\b",
                           body, flags=re.M):
        refs.append(name)
    for name in re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(3\)", body):
        refs.append(name)
    return unique_in_order(refs)


REQUIRED_MAN_MARKERS = (
    ("ring capacity 2048", r"\b2048\b"),
    ("reserve 512", r"\b512\b"),
    ("ordinary limit 1536", r"\b1536\b"),
    ("synthetic flag", r"\bSYNTHETIC\b"),
    ("resync flag", r"\bRESYNC\b"),
    ("receipt timing fallback", r"\breceipt\b"),
    ("null-handle behavior", r"\bNULL\b"),
    ("borrowed ownership", r"\bborrowed\b"),
    ("owned snapshots", r"\bowned\b"),
    ("threading section", r"^\.Sh\s+THREADING\s*$"),
    ("behavior section", r"^\.Sh\s+BEHAVIOR\s*$"),
    ("example section", r"^\.Sh\s+EXAMPLE\s*$"),
)


def public_api_functions(header_text: str):
    text = strip_comments(header_text)
    return unique_in_order(re.findall(
        r"TACT_API\s+[^;]*?\b(tact_[A-Za-z0-9_]+)\s*\(", text, flags=re.S
    ))


def main(argv: list[str] | None = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if not args:
        root = Path(__file__).resolve().parent.parent
        header = root / "include"
        man_dir = root / "man"
    elif len(args) == 2:
        header = Path(args[0])
        man_dir = Path(args[1])
    else:
        print(
            f"usage: {Path(sys.argv[0]).name} [include-dir man-dir]",
            file=sys.stderr,
        )
        return 2

    header_paths: list[Path]
    if header.is_dir():
        header_paths = sorted(header.glob("tactus*.h"))
    elif header.is_file():
        header_paths = [header]
        if header.name == "tactus.h":
            for sibling in ("tactus_backend.h", "tactus_fake.h"):
                candidate = header.parent / sibling
                if candidate.is_file():
                    header_paths.append(candidate)
    else:
        print(f"error: header not found: {header}", file=sys.stderr)
        return 2
    if not header_paths:
        print(f"error: no public headers found in: {header}", file=sys.stderr)
        return 2
    if not man_dir.is_dir():
        print(f"error: man directory not found: {man_dir}", file=sys.stderr)
        return 2

    page_paths = sorted(man_dir.glob("*.3"))
    if not page_paths:
        print(f"error: no section 3 man pages in {man_dir}", file=sys.stderr)
        return 2

    pages = {path.name: path.read_text(encoding="utf-8")
             for path in page_paths}
    all_man_text = "\n".join(pages.values())
    page_names = {path.stem for path in page_paths}

    public_ids = []
    api_functions = []
    for header_path in header_paths:
        header_text = header_path.read_text(encoding="utf-8")
        public_ids.extend(extract_public_identifiers(header_text))
        api_functions.extend(public_api_functions(header_text))
    public_ids = unique_in_order(public_ids)
    api_functions = unique_in_order(api_functions)

    missing = [ident for ident in public_ids
               if not contains_token(all_man_text, ident)]
    functions_match = re.search(
        r"^\.Sh\s+FUNCTIONS\s*$(.*?)(?=^\.Sh\s+|\Z)",
        all_man_text, flags=re.S | re.M)
    functions_text = functions_match.group(1) if functions_match else ""
    undocumented_functions = [name for name in api_functions
                              if not contains_token(functions_text, name)]
    missing_markers = [label for label, pattern in REQUIRED_MAN_MARKERS
                       if re.search(pattern, all_man_text,
                                    flags=re.I | re.M) is None]
    legacy = [ident for ident in LEGACY_IDENTIFIERS
              if contains_token(all_man_text, ident)]

    unresolved_see_also = []
    missing_name_section = []
    for filename, text in sorted(pages.items()):
        if not re.search(r"^\.Sh\s+NAME\s*$", text, flags=re.M):
            missing_name_section.append(filename)
        for ref in extract_see_also(text):
            if ref not in page_names:
                unresolved_see_also.append((filename, ref))

    failures = 0
    if missing:
        failures += 1
        print(f"FAIL: {len(missing)} public identifier(s) missing from man pages:")
        for ident in missing:
            print(f"  - {ident}")
    if undocumented_functions:
        failures += 1
        print("FAIL: public function(s) missing from man FUNCTIONS section:")
        for name in undocumented_functions:
            print(f"  - {name}")
    if missing_markers:
        failures += 1
        print("FAIL: required behavioral/edge-case marker(s) missing from man:")
        for label in missing_markers:
            print(f"  - {label}")
    if legacy:
        failures += 1
        print(f"FAIL: legacy 0.1 identifier(s) found in man pages:")
        for ident in legacy:
            print(f"  - {ident}")
    if unresolved_see_also:
        failures += 1
        print("FAIL: unresolved SEE ALSO section 3 references:")
        for filename, ref in unresolved_see_also:
            print(f"  - {filename}: {ref}(3) -> man/{ref}.3 not shipped")
    if missing_name_section:
        failures += 1
        print("FAIL: man page(s) without a NAME section:")
        for filename in missing_name_section:
            print(f"  - {filename}")

    if failures:
        print(f"\n{len(public_ids)} public identifiers checked; "
              f"{len(page_paths)} man pages; checks FAILED.")
        return 1

    print(f"OK: all {len(public_ids)} public identifiers from "
          f"{len(header_paths)} public header(s) are documented in "
          f"{len(page_paths)} man page(s).")
    print(f"OK: all {len(api_functions)} public functions have FUNCTIONS entries.")
    print("OK: behavioral and edge-case markers are present.")
    print("OK: no legacy 0.1 identifiers found.")
    print("OK: all SEE ALSO (3) references resolve to shipped page names.")
    print("OK: every shipped man page has a NAME section.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
