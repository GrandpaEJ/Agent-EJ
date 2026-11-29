#!/bin/sh
# Deterministic ASan/UBSan fuzzing for the hand-written inflater.
# Usage: tests/test_inflate_fuzz.sh [iterations]
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
T=${TMPDIR:-/tmp/opencode}/agent-ej-inflate-fuzz.$$
mkdir -p "$T"
trap 'rm -rf "$T"' EXIT INT TERM
CC=${CC:-cc}
ITERS=${1:-3000}

"$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -Wall -Wextra \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -I"$ROOT/include" -I"$ROOT/src/android/smali" \
    -o "$T/fuzz" "$ROOT/tests/test_inflate_fuzz.c" \
    "$ROOT/src/formats/zip/format_zip_deflate.c" \
    "$ROOT/src/formats/zip/format_zip_huff.c" \
    "$ROOT/src/formats/zip/format_zip_inflate.c"

ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1 \
    timeout 120 "$T/fuzz" "$ITERS"
