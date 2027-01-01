#!/usr/bin/env bash
# Replays the UI smoke script headlessly in a throwaway home directory and checks every
# screenshot was produced. Usage: tools/check_ui.sh <build-dir>
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "$1" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/home/Downloads" "$work/out"
: > "$work/home/Downloads/Example.ipa"

HOME="$work/home" XDG_DATA_HOME="$work/data" XDG_CACHE_HOME="$work/cache" XDG_CONFIG_HOME="$work/config" \
    "$build/iloader" --render "$work/out" --script "$root/tests/ui/smoke.script"
expected=$(grep -c '^shot ' "$root/tests/ui/smoke.script")
produced=$(find "$work/out" -name '*.png' | wc -l)
if [ "$produced" -ne "$expected" ]; then
    echo "expected $expected screenshots, got $produced"
    exit 1
fi
echo "$produced screens rendered"
