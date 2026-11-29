#!/usr/bin/env bash
# Wrapper for the legacy ZIP smoke test.  The C file needs the ZIP module and
# a scratch directory; the harness's single-TU discovery compile cannot link
# it.  Keeping this .sh also makes discovery skip tests/test_zip.c itself.
set -eu
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=tests/sdk.sh
. "$ROOT/tests/sdk.sh"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/ej-test-zip.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT
CC_CMD=${CC:-cc}
# shellcheck disable=SC2086
ej_timeout "${EJ_TOOL_TIMEOUT:-120}" $CC_CMD -std=c11 -D_POSIX_C_SOURCE=200809L \
    -I"$ROOT/include" -I"$ROOT/src/android/smali" -I"$ROOT/src/android/arsc" \
    -o "$OUT/test_zip" "$ROOT/tests/test_zip.c" "$ROOT"/src/formats/zip/*.c
ej_timeout "${EJ_TOOL_TIMEOUT:-120}" "$OUT/test_zip" "$OUT"
