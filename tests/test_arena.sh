#!/usr/bin/env bash
# Builds and runs tests/test_arena.c against src/core/arena.c with cc.
# Runs a plain build and, when the toolchain supports them, an
# AddressSanitizer + UndefinedBehaviorSanitizer build.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CC="${CC:-cc}"
W="${TMPDIR:-/tmp}/ej-arena-test.$$"
mkdir -p "$W" || { echo "FAIL - cannot create $W"; exit 1; }
trap 'rm -rf "$W"' EXIT

BASE_FLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -I"$ROOT/include"
            -Wall -Wextra -Werror -O1 -g)
SRC=("$ROOT/tests/test_arena.c" "$ROOT/src/core/arena.c")

run() { # label, extra compiler flags...
    local label="$1"
    shift
    local bin="$W/t-$label"
    if ! "$CC" "${BASE_FLAGS[@]}" "$@" -o "$bin" "${SRC[@]}"; then
        echo "  FAIL - $label build"
        return 1
    fi
    if ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
       UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 "$bin"; then
        echo "  ok   - $label"
        return 0
    fi
    echo "  FAIL - $label run"
    return 1
}

FAIL=0
echo "== arena tests (CC=$CC) =="

run plain || FAIL=1

if "$CC" "${BASE_FLAGS[@]}" -fsanitize=address,undefined -fno-omit-frame-pointer \
        -o "$W/t-probe" "${SRC[@]}" >/dev/null 2>&1; then
    rm -f "$W/t-probe"
    run asan-ubsan -fsanitize=address,undefined -fno-omit-frame-pointer || FAIL=1
else
    echo "  skip - asan/ubsan not available with this compiler"
fi

if [ "$FAIL" -eq 0 ]; then
    echo "== ok =="
else
    echo "== FAILED =="
fi
exit "$FAIL"
