#!/usr/bin/env bash
# Builds and runs the procman core test, an ASan/UBSan copy, and the tool-layer
# JSON test (proc_list/proc_info/proc_kill). No Makefile or obj/ writes.
set -eu

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

OUT_DIR="${TMPDIR:-/tmp}/opencode/procman-work"
mkdir -p "$OUT_DIR"
CC="${CC:-cc}"
CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude -Wall -Wextra -Werror)
CORE=(src/core/procman.c tests/test_procman.c)
TOOL=("${CORE[@]}" src/tools/tool_procman.c vendor/cJSON/cJSON.c)

run_plain() {
    local bin="$OUT_DIR/test_procman" label="$1"; shift
    if ! "$CC" "${CFLAGS[@]}" "$@" -o "$bin"; then
        echo "FAIL test_procman ($label compile)"
        exit 1
    fi
    if "$bin"; then
        echo "ok test_procman ($label)"
    else
        local rc=$?
        echo "FAIL test_procman ($label exit $rc)"
        exit "$rc"
    fi
}

run_san() {
    local bin="$OUT_DIR/test_procman_san" label="$1"; shift
    if ! "$CC" "${CFLAGS[@]}" -fsanitize=address,undefined \
            -fno-omit-frame-pointer -g "$@" -o "$bin"; then
        echo "FAIL test_procman ($label sanitizer compile)"
        exit 1
    fi
    if ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$bin"; then
        echo "ok test_procman ($label asan/ubsan)"
    else
        local rc=$?
        echo "FAIL test_procman ($label asan/ubsan exit $rc)"
        exit "$rc"
    fi
}

run_plain core "${CORE[@]}"
run_san core "${CORE[@]}"
run_plain tools -DTEST_TOOLS -Ivendor/cJSON "${TOOL[@]}"
run_san tools -DTEST_TOOLS -Ivendor/cJSON "${TOOL[@]}"
