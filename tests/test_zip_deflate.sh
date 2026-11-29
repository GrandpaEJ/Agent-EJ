#!/usr/bin/env bash
# Wrapper for the legacy deflated-ZIP debug test.  Builds a deterministic
# deflate fixture, links the ZIP module, and runs the C program against it.
set -eu
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=tests/sdk.sh
. "$ROOT/tests/sdk.sh"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/ej-test-zipd.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT
command -v zip >/dev/null 2>&1 || { echo "skip: zip not found"; exit 0; }
CC_CMD=${CC:-cc}

mkdir -p "$OUT/tree"
{
    printf 'hello deflate\n'
    i=0
    while [ "$i" -lt 200 ]; do
        printf '%s\n' 'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA'
        i=$((i + 1))
    done
} > "$OUT/tree/hello.txt"
rm -f "$OUT/test_deflate.zip"
(cd "$OUT/tree" && zip -q -9 "$OUT/test_deflate.zip" hello.txt)

# shellcheck disable=SC2086
ej_timeout "${EJ_TOOL_TIMEOUT:-120}" $CC_CMD -std=c11 -D_POSIX_C_SOURCE=200809L \
    -I"$ROOT/include" -I"$ROOT/src/android/smali" -I"$ROOT/src/android/arsc" \
    -o "$OUT/test_zip_deflate" "$ROOT/tests/test_zip_deflate.c" \
    "$ROOT"/src/formats/zip/*.c
ej_timeout "${EJ_TOOL_TIMEOUT:-120}" "$OUT/test_zip_deflate" "$OUT"
