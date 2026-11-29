#!/usr/bin/env bash
# Build and run the native ELF parser tests (plain + ASan/UBSan).
set -u

cd "$(dirname "$0")/.." || exit 1
CC="${CC:-cc}"
OUT="${TMPDIR:-/tmp}/agent-ej-elf-test.$$"
SRC="src/formats/elf/format_elf.c src/formats/elf/format_elf_sec.c \
src/formats/elf/format_elf_sym.c src/formats/elf/format_elf_report.c"
CFLAGS="-std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude -Wall -Wextra -Werror -g"
fail=0

mkdir -p "$OUT" || exit 1
trap 'rm -rf "$OUT"' EXIT

echo "== plain build"
# shellcheck disable=SC2086
if $CC $CFLAGS -O2 -o "$OUT/test_elf" tests/test_elf.c $SRC; then
    if "$OUT/test_elf"; then
        echo "PASS plain"
    else
        echo "FAIL plain run"
        fail=1
    fi
else
    echo "FAIL plain build"
    fail=1
fi

echo "== asan/ubsan build"
# shellcheck disable=SC2086
if $CC $CFLAGS -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
        -o "$OUT/test_elf_san" tests/test_elf.c $SRC; then
    if ASAN_OPTIONS=detect_leaks=1 \
       UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
       "$OUT/test_elf_san"; then
        echo "PASS sanitizer"
    else
        echo "FAIL sanitizer run"
        fail=1
    fi
else
    echo "FAIL sanitizer build"
    fail=1
fi

echo "== line limits"
for f in $SRC tests/test_elf.c; do
    n=$(wc -l < "$f")
    echo "LOC $f: $n"
    if [ "$n" -gt 250 ]; then
        echo "FAIL $f exceeds 250 lines"
        fail=1
    fi
done

if [ "$fail" -eq 0 ]; then
    echo "ok: all ELF tests passed"
else
    echo "FAIL: ELF tests"
fi
exit "$fail"
