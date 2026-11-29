#!/usr/bin/env bash
# Builds and runs tests/test_mmap_file.c under ASan/UBSan when available.
set -eu
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="/tmp/opencode/mmap-work"
mkdir -p "$WORK"
OUT="$(mktemp -d "$WORK/test.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT

read -r -a CC_CMD <<< "${CC:-cc}"
CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -I"$ROOT/include"
        -Wall -Wextra -Werror)
SAN=(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
SRC=("$ROOT/tests/test_mmap_file.c" "$ROOT/src/core/mmap_file.c")

build() {
    "${CC_CMD[@]}" "${CFLAGS[@]}" "$@" -o "$OUT/t" "${SRC[@]}" 2>"$OUT/build.log"
}

if ! build "${SAN[@]}"; then
    echo "note: sanitizer build unavailable; retrying without"
    if ! build; then
        cat "$OUT/build.log" >&2
        echo "FAIL - build"
        exit 1
    fi
fi

if EJ_MAP_TMPDIR="$OUT" "$OUT/t"; then
    echo "ok - tests/test_mmap_file"
else
    echo "FAIL - tests/test_mmap_file"
    exit 1
fi
