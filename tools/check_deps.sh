#!/usr/bin/env bash
# Tier A link check: shipped binaries may depend on libc (and libm) only, and must not contain any
# C++ standard library or exception runtime code.
# Usage: tools/check_deps.sh <binary>...
set -u

status=0
for bin in "$@"; do
    if [ ! -f "$bin" ]; then
        echo "$bin: not found"
        status=1
        continue
    fi

    while read -r lib; do
        case $lib in
            libc.so.6 | libm.so.6) ;;
            *)
                echo "$bin: links $lib (only libc.so.6 / libm.so.6 are allowed)"
                status=1
                ;;
        esac
    done < <(readelf -d "$bin" | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p')

    while read -r symbol; do
        case $symbol in
            *@GLIBC_* | __gmon_start__ | _ITM_deregisterTMCloneTable | _ITM_registerTMCloneTable) ;;
            *)
                echo "$bin: undefined symbol $symbol does not come from glibc"
                status=1
                ;;
        esac
    done < <(nm -D --undefined-only "$bin" | awk '{print $NF}')

    # Functions, typeinfo and vtables in namespace std, or exception runtime entry points.
    runtime=$(nm "$bin" | awk '{print $NF}' | grep -E '^(_ZN?St|_ZT[ISV]N?St|__cxa_(throw|allocate_exception|begin_catch|end_catch|rethrow)|__gxx_personality)' || true)
    if [ -n "$runtime" ]; then
        echo "$bin: contains C++ runtime symbols:"
        echo "$runtime" | head -20 | sed 's/^/    /'
        status=1
    fi
done
exit $status
