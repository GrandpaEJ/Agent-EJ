#!/usr/bin/env bash
# Builds and runs the standalone system-wide sysinfo test twice:
# plain (-Wall -Wextra -Werror) and ASan/UBSan. No Makefile/obj dependency.
set -eu

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

OUT_DIR="${TMPDIR:-/tmp}/opencode/sysinfo-work"
mkdir -p "$OUT_DIR"
BIN="$OUT_DIR/test_sysinfo"
SAN="$OUT_DIR/test_sysinfo_san"
CC="${CC:-cc}"
CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude -Wall -Wextra -Werror)
SRCS=(src/core/sysinfo.c tests/test_sysinfo.c)

if ! "$CC" "${CFLAGS[@]}" "${SRCS[@]}" -o "$BIN"; then
    echo "FAIL test_sysinfo (plain compile)"
    exit 1
fi
if "$BIN"; then
    echo "ok test_sysinfo (plain)"
else
    rc=$?
    echo "FAIL test_sysinfo (plain exit $rc)"
    exit "$rc"
fi

if ! "$CC" "${CFLAGS[@]}" -fsanitize=address,undefined \
        -fno-omit-frame-pointer -g "${SRCS[@]}" -o "$SAN"; then
    echo "FAIL test_sysinfo (sanitizer compile)"
    exit 1
fi
if ASAN_OPTIONS=detect_leaks=1 "$SAN"; then
    echo "ok test_sysinfo (asan/ubsan)"
else
    rc=$?
    echo "FAIL test_sysinfo (asan/ubsan exit $rc)"
    exit "$rc"
fi
