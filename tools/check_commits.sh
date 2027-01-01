#!/usr/bin/env bash
# Fails if any commit message in history has a Co-Authored-By trailer.
set -u

root=$(cd "$(dirname "$0")/.." && pwd)
if ! git -C "$root" rev-parse --verify -q HEAD > /dev/null; then
    exit 0
fi
offenders=$(git -C "$root" log --format='%h %s%n%b%x00' | awk 'BEGIN { RS = "\0" } tolower($0) ~ /(^|\n)[[:space:]]*co-authored-by:/ { split($0, lines, "\n"); print lines[1] }')
if [ -n "$offenders" ]; then
    echo "commits with a Co-Authored-By line:"
    echo "$offenders" | sed 's/^/    /'
    exit 1
fi
