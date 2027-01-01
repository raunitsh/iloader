#!/usr/bin/env bash
# Fails if any project C++ file differs from what _clang-format produces.
# Usage: tools/check_format.sh [file...]   (default: everything under src, tests, tools/lint)
set -u

root=$(cd "$(dirname "$0")/.." && pwd)
if [ $# -gt 0 ]; then
    files=("$@")
else
    mapfile -t files < <("$root/tools/list_sources.sh" src tests tools/lint)
fi
[ ${#files[@]} -eq 0 ] && exit 0
clang-format --dry-run -Werror "${files[@]}"
