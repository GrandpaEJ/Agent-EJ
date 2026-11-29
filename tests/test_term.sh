#!/usr/bin/env bash
# Builds the PTY engine, its tool wrapper and tests/test_term.c, then runs the
# test in plain and (when available) ASan/UBSan builds.
#
# ASAN_OPTIONS=detect_leaks=0 is required: term tests fork children that
# exercise the PTY and exec a shell.  LeakSanitizer does not follow exec and
# can report inside the forked child; leak checking is therefore disabled for
# these fork/exec tests (the parent's fd table and reaping are checked
# explicitly by the test instead).
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${TMPDIR:-/tmp}/opencode/term-work"
mkdir -p "$WORK" || { echo "FAIL - cannot create $WORK"; exit 1; }
OUT="$(mktemp -d "$WORK/test.XXXXXX")" || exit 1
trap 'rm -rf "$OUT"' EXIT

read -r -a CC_CMD <<< "${CC:-cc}"
CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -I"$ROOT/include"
        -I"$ROOT/vendor/cJSON" -Wall -Wextra -Werror -O1 -g)
SAN=(-fsanitize=address,undefined -fno-omit-frame-pointer)
SRC=("$ROOT/tests/test_term.c" "$ROOT/src/core/term.c"
     "$ROOT/src/tools/tool_term.c" "$ROOT/vendor/cJSON/cJSON.c")

build() { # binary, extra flags...
    local bin="$1"
    shift
    "${CC_CMD[@]}" "${CFLAGS[@]}" "$@" -o "$bin" "${SRC[@]}" \
        2>"$OUT/build.log"
}

run_one() { # label, binary
    local label="$1" bin="$2"
    if [ ! -x "$bin" ]; then
        echo "  FAIL - $label build"
        cat "$OUT/build.log" >&2 2>/dev/null || true
        return 1
    fi
    if SHELL=/bin/sh ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
       UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 "$bin"; then
        echo "  ok   - $label"
        return 0
    fi
    echo "  FAIL - $label run"
    return 1
}

FAIL=0
echo "== term tests (CC=${CC:-cc}) =="
build "$OUT/t-plain" || true
run_one plain "$OUT/t-plain" || FAIL=1

if build "$OUT/t-san" "${SAN[@]}"; then
    run_one asan-ubsan "$OUT/t-san" || FAIL=1
else
    echo "  skip - asan/ubsan not available with this compiler"
fi

if [ "$FAIL" -eq 0 ]; then
    echo "== ok =="
else
    echo "== FAILED =="
fi
exit "$FAIL"
