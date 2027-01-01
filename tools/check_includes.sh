#!/usr/bin/env bash
# Enforces the Tier A include allowlist, #pragma once and lower_snake file names in src/ and tests/.
# Angle-bracket includes must be C/system headers (*.h) or one of the runtime-free C++ headers below.
set -u

root=$(cd "$(dirname "$0")/.." && pwd)
allowed_cxx=" cstddef cstdint type_traits new initializer_list limits bit concepts utility "
status=0

mapfile -t files < <("$root/tools/list_sources.sh" src tests)
for file in "${files[@]}"; do
    rel=${file#"$root"/}
    base=$(basename "$file")
    if ! [[ $base =~ ^[a-z0-9_]+\.(cpp|h)$ ]]; then
        echo "$rel: file names must be lower_snake.cpp / lower_snake.h"
        status=1
    fi
    if [[ $file == *.h ]] && ! grep -qx '#pragma once' "$file"; then
        echo "$rel: headers must use #pragma once"
        status=1
    fi
    while IFS=: read -r line header; do
        if [[ $header == *.h ]]; then
            continue
        fi
        if [[ $allowed_cxx != *" $header "* ]]; then
            echo "$rel:$line: <$header> is not allowed (C++ standard library); allowed: $allowed_cxx"
            status=1
        fi
    done < <(grep -nE '^[[:space:]]*#[[:space:]]*include[[:space:]]*<[^>]+>' "$file" | sed -E 's/^([0-9]+):[^<]*<([^>]+)>.*/\1:\2/')
done
exit $status
