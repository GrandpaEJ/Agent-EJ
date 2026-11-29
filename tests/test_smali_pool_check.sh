#!/usr/bin/env bash
# Builds tests/test_smali_pool_check.c against the assembler sources and runs
# it (issue #38).  No make/obj or zig is required: the handful of translation
# units the validator needs are linked directly with ${CC:-cc}.
set -eu
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/agent-ej-pool.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT
CC_CMD=${CC:-cc}
SRCS="
src/android/smali/smali_pool.c
src/android/smali/smali_pool_check.c
src/android/smali/smali_error.c
src/android/smali/smali_typelist.c
src/android/smali/smali_free.c
src/android/smali/smali_annot.c
src/android/smali/smali_lexer.c
src/android/smali/smali_blobset.c
src/android/smali/smali_buf.c
"
# shellcheck disable=SC2086
${CC_CMD} -std=c11 -D_POSIX_C_SOURCE=200809L \
    -Iinclude -Isrc/android/smali -Isrc/android/arsc \
    -o "$OUT/t" tests/test_smali_pool_check.c $SRCS
"$OUT/t"
