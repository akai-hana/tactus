#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Install the built tree and verify CMake/pkg-config consumers plus man pages.
# Usage: tools/install_smoke.sh <build-dir> <prefix> [source-dir]
set -eu

if [ "$#" -lt 2 ]; then
    echo "usage: $0 <build-dir> <prefix> [source-dir]" >&2
    exit 2
fi

build_dir=$1
prefix=$2
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src_dir=${3:-$(CDPATH= cd -- "$script_dir/.." && pwd)}
work_dir=$(mktemp -d "${TMPDIR:-/tmp}/tactus-smoke.XXXXXX")
trap 'rm -rf "$work_dir"' EXIT HUP INT TERM

cmake --install "$build_dir" --prefix "$prefix" >/dev/null

pc_file=$(find "$prefix" -name tactus.pc -type f | head -n 1)
if [ -z "$pc_file" ]; then
    echo "install smoke: tactus.pc was not installed" >&2
    exit 1
fi
pc_dir=$(dirname "$pc_file")

header_file=$(find "$prefix" -name tactus.h -type f | head -n 1)
if [ -z "$header_file" ]; then
    echo "install smoke: tactus.h was not installed" >&2
    exit 1
fi
inc_dir=$(dirname "$header_file")

# Extract the documented C examples so they cannot silently drift out of
# compilation.
readme_src="$work_dir/readme_example.c"
awk '
$0 == "### C" { in_section=1; next }
in_section && $0 == "```c" { in_code=1; next }
in_code && $0 == "```" { exit }
in_code { print }
' "$src_dir/README.md" > "$readme_src"
if ! grep -q 'int main' "$readme_src"; then
    echo "install smoke: failed to extract README C example" >&2
    exit 1
fi

man_src="$work_dir/man_example.c"
awk '
$0 == ".Sh EXAMPLE" { in_example=1; next }
in_example && $0 == ".Bd -literal -offset indent" { in_code=1; next }
in_code && $0 == ".Ed" { exit }
in_code { print }
' "$src_dir/man/tactus.3" | sed 's/\\\\/\\/g' > "$man_src"
if ! grep -q 'int main' "$man_src"; then
    echo "install smoke: failed to extract man/tactus.3 example" >&2
    exit 1
fi

if ! command -v pkg-config >/dev/null 2>&1; then
    echo "install smoke: pkg-config not available; skipping pkg-config consumer" >&2
else
    PKG_CONFIG_PATH="$pc_dir${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
    export PKG_CONFIG_PATH
    pkg_cflags=$(pkg-config --cflags tactus)
    pkg_libs=$(pkg-config --libs tactus)
    for example_src in "$src_dir/examples/generic.c" "$src_dir/examples/capture.c" "$readme_src" "$man_src"; do
        example_name=$(basename "$example_src" .c)
        cc -std=c11 -O2 -Wall -Wextra -Wpedantic \
            "$example_src" $pkg_cflags $pkg_libs \
            -o "$work_dir/pkg-$example_name"
    done
fi

mkdir -p "$work_dir/consumer"
cat > "$work_dir/consumer/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.16)
project(tactus_consumer C)
find_package(tactus CONFIG REQUIRED)
add_executable(consumer "$src_dir/examples/generic.c")
target_link_libraries(consumer PRIVATE tactus::tactus)
set_property(TARGET consumer PROPERTY C_STANDARD 11)
add_executable(capture_consumer "$src_dir/examples/capture.c")
target_link_libraries(capture_consumer PRIVATE tactus::tactus)
set_property(TARGET capture_consumer PROPERTY C_STANDARD 11)
add_executable(readme_consumer "$readme_src")
target_link_libraries(readme_consumer PRIVATE tactus::tactus)
set_property(TARGET readme_consumer PROPERTY C_STANDARD 11)
add_executable(man_consumer "$man_src")
target_link_libraries(man_consumer PRIVATE tactus::tactus)
set_property(TARGET man_consumer PROPERTY C_STANDARD 11)
EOF
cmake -S "$work_dir/consumer" -B "$work_dir/consumer-build" \
    -DCMAKE_PREFIX_PATH="$prefix" >/dev/null
cmake --build "$work_dir/consumer-build" >/dev/null

man_root=$(find "$prefix" -path '*/man3/tactus.3' -type f | head -n 1)
if [ -z "$man_root" ]; then
    echo "install smoke: installed man/tactus.3 not found" >&2
    exit 1
fi
if command -v c++ >/dev/null 2>&1; then
    cat > "$work_dir/header_check.cpp" <<'EOF'
#include <tactus.h>
#include <tactus_backend.h>
int main() {
    tact_config config = tact_config_default();
    config.backend = TACT_BACKEND_NONE;
    tact *input = tact_open(&config);
    if (input) tact_close(input);
    return 0;
}
EOF
    c++ -std=c++17 -Wall -Wextra -Wpedantic -I"$inc_dir" \
        -fsyntax-only "$work_dir/header_check.cpp"
fi
man_dir=$(dirname "$man_root")
man_prefix=$(dirname "$man_dir")
echo "install smoke: installed man page at $man_root"

if command -v man >/dev/null 2>&1; then
    MANPATH="$man_prefix" man -w 3 tactus >/dev/null
fi
if command -v mandoc >/dev/null 2>&1; then
    mandoc -T lint -Werror "$man_dir"/*.3
else
    echo "install smoke: mandoc not available; skipping installed man lint" >&2
fi
if command -v groff >/dev/null 2>&1; then
    for page in "$man_dir"/*.3; do
        groff -mdoc -z "$page"
    done
fi
if command -v python3 >/dev/null 2>&1 && [ -f "$src_dir/tools/check_man_coverage.py" ]; then
    python3 "$src_dir/tools/check_man_coverage.py" "$header_file" "$man_dir"
fi

echo "install smoke: OK"
