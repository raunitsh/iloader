#!/usr/bin/env bash
# Prints project C++ files (tracked and untracked, not ignored) under the given directories.
# Usage: tools/list_sources.sh <dir>...
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
git -C "$root" ls-files --cached --others --exclude-standard -- "$@" | grep -E '\.(cpp|h)$' | sed "s|^|$root/|" || true
