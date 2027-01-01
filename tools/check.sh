#!/usr/bin/env bash
# Runs every rule check and the tests. Usage: tools/check.sh [build-dir]
# Also available as: cmake --build build --target check
set -u

root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "${1:-$root/build}" && pwd)
failed=()

step ()
{
    local name=$1
    shift
    echo "==> $name"
    if "$@"; then
        echo "    ok"
    else
        failed+=("$name")
    fi
}

step format "$root/tools/check_format.sh"
step includes "$root/tools/check_includes.sh"
step lint-selftest python3 -I "$root/tools/lint/tests/selftest.py" "$build"
step tidy "$root/tools/check_tidy.sh" "$build"
step deps "$root/tools/check_deps.sh" "$build/iloader" "$build/iloader-cli" "$build/iloader-tests"
step tests "$build/iloader-tests"
step sign-verify "$root/tools/check_signing.sh" "$build"
step ui-smoke "$root/tools/check_ui.sh" "$build"
step commits "$root/tools/check_commits.sh"

if [ ${#failed[@]} -ne 0 ]; then
    echo "FAILED: ${failed[*]}"
    exit 1
fi
echo "all checks passed"
