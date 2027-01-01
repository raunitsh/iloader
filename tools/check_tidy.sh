#!/usr/bin/env bash
# Runs clang-tidy with the iLoader plugin (see .clang-tidy) over project sources.
# Headers are checked through the .cpp files that include them.
# Usage: tools/check_tidy.sh <build-dir> [file.cpp...]   (default: every .cpp in src and tests)
set -u

root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "$1" && pwd)
shift
plugin="$build/tools/lint/libiloader-tidy.so"

if [ ! -f "$build/compile_commands.json" ]; then
    echo "no compile_commands.json in $build; configure with: cmake --preset dev"
    exit 1
fi
if [ ! -f "$plugin" ]; then
    echo "lint plugin not built: $plugin (cmake --build $build --target iloader-tidy)"
    exit 1
fi

if [ $# -gt 0 ]; then
    files=("$@")
else
    mapfile -t files < <("$root/tools/list_sources.sh" src tests | grep '\.cpp$')
fi
[ ${#files[@]} -eq 0 ] && exit 0

printf '%s\n' "${files[@]}" |
    xargs -P "$(nproc)" -n 1 clang-tidy -p "$build" --load="$plugin" --quiet 2>&1 |
    grep -vE '^[0-9]+ warnings? (and [0-9]+ errors? )?generated\.$|^Suppressed [0-9]+ warnings|^Use -header-filter|^Use -system-headers'
exit "${PIPESTATUS[1]}"
