#!/usr/bin/env bash
# Deterministic ASan/UBSan fuzzing for the native AXML and resources.arsc
# readers/writers.  No downloads, no repo writes: everything happens in
# /tmp/opencode.
#
# The harness itself is tests/fuzz_axml_arsc.c.  It builds an AXML seed with
# axml_assemble_text(), builds a small synthetic resources.arsc byte by byte,
# and mutates them with a seeded PRNG.  The 500-iteration runs below are the
# requested robustness check; the truncation sweep is a separate safety net.
#
# Usage: tests/test_axml_arsc_fuzz.sh
set -u
set -o pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CC="${CC:-cc}"
W="$(mktemp -d /tmp/opencode/axmlarsc.XXXXXX)"
trap 'rm -rf "$W"' EXIT INT TERM
# A sanitizer abort must not leave core files in the checkout.
ulimit -c 0 2>/dev/null || true
PASS=0
FAIL=0

ok()  { PASS=$((PASS + 1)); printf '  ok   - %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf '  FAIL - %s\n' "$1"; }
note(){ printf '  note - %s\n' "$1"; }

echo "== native AXML / resources.arsc fuzz (ASan + UBSan) =="

for tool in "$CC" timeout; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "  FAIL - required tool not found: $tool"
        exit 1
    }
done

# ---------------------------------------------------------------------------
# Build.  Every parser object needs the sanitizer flags too; instrumenting only
# the harness would silently disable the checks in the code under test.
# ---------------------------------------------------------------------------
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
INC="-I$ROOT/include -I$ROOT/src/android/smali -I$ROOT/src/android/arsc -I$ROOT/src/android/apk"
CFLAGS="-std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g $SAN $INC"
CFLAGS_SRC="$CFLAGS -w"
CFLAGS_HARNESS="$CFLAGS -Wall -Wextra -Werror"

for src in "$ROOT/tests/fuzz_axml_arsc.c" \
           "$ROOT/tests/fuzz_axml_arsc_mutate.c" \
           "$ROOT/tests/fuzz_axml_arsc_axml.c" \
           "$ROOT/tests/fuzz_axml_arsc_arsc.c" \
           "$ROOT/tests/fuzz_axml_arsc_build.c" \
           "$ROOT/tests/fuzz_axml_arsc_repro.c"; do
    obj="$W/$(basename "$src" .c).o"
    if ! "$CC" $CFLAGS_HARNESS -c "$src" -o "$obj"; then
        bad "harness compiles warning-free"
        exit 1
    fi
done
ok "harness compiles warning-free (-Wall -Wextra -Werror)"

build_fail=0
for src in "$ROOT"/src/android/axml/*.c \
           "$ROOT"/src/android/arsc/*.c \
           "$ROOT"/src/android/apk/format_apk_config.c; do
    obj="$W/$(basename "$src" .c).o"
    if ! "$CC" $CFLAGS_SRC -c "$src" -o "$obj"; then
        echo "  FAIL - cannot compile $src"
        build_fail=1
    fi
done
if [ "$build_fail" -ne 0 ]; then
    bad "parser sources compile"
    exit 1
fi
if ! "$CC" $SAN -o "$W/fuzz" "$W"/*.o; then
    bad "link"
    exit 1
fi
ok "AXML/ARSC sources compile and link"

export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1:allocator_may_return_null=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"

# ---------------------------------------------------------------------------
# Run one command, capture its log, and print the first sanitizer frames on a
# failure.  `run_case NAME -- command...`
# ---------------------------------------------------------------------------
run_case() {
    local name="$1"
    shift
    [ "$1" = "--" ] && shift
    local start end rc ms
    start=$(date +%s%N)
    timeout 60 "$@" >"$W/case.log" 2>&1
    rc=$?
    end=$(date +%s%N)
    ms=$(((end - start) / 1000000))
    if [ "$rc" -eq 0 ]; then
        ok "$name (${ms} ms)"
        if [ -s "$W/case.log" ]; then
            sed -n 's/^\(\[\(axml\|arsc\|validate\|fuzz_axml_arsc\)\].*\)$/         \1/p' \
                "$W/case.log" | tail -3
        fi
        return 0
    fi

    bad "$name (exit $rc, ${ms} ms)"
    printf '         cmd:'
    printf ' %q' "$@"
    printf '\n'
    if grep -q 'ERROR: AddressSanitizer' "$W/case.log"; then
        grep -m1 -A16 'ERROR: AddressSanitizer' "$W/case.log" | sed 's/^/         /'
    elif grep -q 'runtime error:' "$W/case.log"; then
        grep -m1 -A6 'runtime error:' "$W/case.log" | sed 's/^/         /'
    else
        tail -15 "$W/case.log" | sed 's/^/         /'
    fi
    local last
    last=$(grep -E '^\[(axml|arsc)\] iter ' "$W/case.log" | tail -1 || true)
    [ -n "$last" ] && printf '         last: %s\n' "$last"
    return 1
}

# ---------------------------------------------------------------------------
# 1. The seeds themselves must be accepted by the public APIs.  This also
#    exercises arsc_build(), arsc_tr_open(), arsc_tr_dump_of() and
#    arsc_tr_encode() on a valid table once, before any mutation.
# ---------------------------------------------------------------------------
run_case "valid seeds open, rebuild and re-parse" -- \
    "$W/fuzz" --validate --seed 1

# A harness self-check: an empty seed keeps the loop alive for the full 500
# iterations (the parser rejects almost every random prefix), so the progress
# counter, time budget and leak check are exercised even when the hostile
# seeds below abort.
: >"$W/empty.bin"
run_case "harness loop: AXML 500 iterations on an empty seed" -- \
    "$W/fuzz" --kind axml --input "$W/empty.bin" --iters 500 --time 5
run_case "harness loop: ARSC 500 iterations on an empty seed" -- \
    "$W/fuzz" --kind arsc --input "$W/empty.bin" --iters 500 --time 5

# ---------------------------------------------------------------------------
# 2. The requested 500-iteration runs, 15 seconds each.  A crash is a real
#    finding (the parser is not crash-resistant) and is reported as FAIL.
# ---------------------------------------------------------------------------
run_case "AXML fuzz: 500 iterations, seed 1" -- \
    "$W/fuzz" --kind axml --seed 1 --iters 500 --time 15 --verbose
run_case "ARSC fuzz: 500 iterations, seed 1" -- \
    "$W/fuzz" --kind arsc --seed 1 --iters 500 --time 15 --verbose

# ---------------------------------------------------------------------------
# 3. Truncation sweep: every prefix of the valid AXML seed, 0..size.
# ---------------------------------------------------------------------------
run_case "AXML truncation sweep (every length)" -- \
    "$W/fuzz" --kind axml --sweep-truncate --seed 1

# ---------------------------------------------------------------------------
# 4. Extra seeds if the checkout or /tmp/opencode has real files.  These are
#    optional: no download and no repo modification.  A missing seed is a
#    skip, not a failure.
# ---------------------------------------------------------------------------
found_arsc=0
while IFS= read -r f; do
    [ -n "$f" ] || continue
    found_arsc=$((found_arsc + 1))
    run_case "ARSC fuzz: real seed $(basename "$f")" -- \
        "$W/fuzz" --kind arsc --input "$f" --iters 100 --time 5 --verbose
done < <(find "$ROOT/tests" /tmp/opencode -maxdepth 4 -name '*.arsc' -type f 2>/dev/null | LC_ALL=C sort | head -3)
[ "$found_arsc" -eq 0 ] && note "no .arsc file found; ARSC used the built-in synthetic table + 12-byte header"

found_axml=0
while IFS= read -r f; do
    [ -n "$f" ] || continue
    found_axml=$((found_axml + 1))
    run_case "AXML fuzz: real seed $(basename "$f")" -- \
        "$W/fuzz" --kind axml --input "$f" --iters 100 --time 5 --verbose
done < <(find "$ROOT/tests" /tmp/opencode -maxdepth 4 -name '*.axml' -type f 2>/dev/null | LC_ALL=C sort | head -3)
[ "$found_axml" -eq 0 ] && note "no .axml file found; AXML used axml_assemble_text()"

if command -v unzip >/dev/null 2>&1; then
    found_apk=0
    while IFS= read -r apk; do
        [ -n "$apk" ] || continue
        base="$(basename "$apk" .apk | tr -c 'A-Za-z0-9._-' '_')"
        man="$W/${base}_AndroidManifest.xml"
        arsc="$W/${base}_resources.arsc"
        if unzip -p "$apk" AndroidManifest.xml >"$man" 2>/dev/null && [ -s "$man" ]; then
            found_apk=$((found_apk + 1))
            run_case "AXML fuzz: $base/AndroidManifest.xml" -- \
                "$W/fuzz" --kind axml --input "$man" --iters 100 --time 5 --verbose
        else
            rm -f "$man"
        fi
        if unzip -p "$apk" resources.arsc >"$arsc" 2>/dev/null && [ -s "$arsc" ]; then
            found_apk=$((found_apk + 1))
            run_case "ARSC fuzz: $base/resources.arsc" -- \
                "$W/fuzz" --kind arsc --input "$arsc" --iters 100 --time 5 --verbose
        else
            rm -f "$arsc"
        fi
    done < <(find "$ROOT" -maxdepth 4 -name '*.apk' -type f 2>/dev/null | LC_ALL=C sort | head -3)
    [ "$found_apk" -eq 0 ] && note "no .apk with AndroidManifest.xml/resources.arsc found"
else
    note "unzip not found; APK seed extraction skipped"
fi

# ---------------------------------------------------------------------------
# 5. Regression reproducers for the bugs this harness found.  Each must now
#    exit cleanly with no ASan/UBSan diagnostic; a re-introduced OOB is a
#    real test failure.
# ---------------------------------------------------------------------------
echo "  -- regression reproducers (must be clean under ASan/UBSan) --"
for r in axml axml-chunk arsc arsc-pool arsc-global arsc-model; do
    timeout 20 "$W/fuzz" --repro "$r" >"$W/repro_$r.log" 2>&1
    rc=$?
    if [ "$rc" -eq 0 ] && ! grep -qE 'ERROR: AddressSanitizer|runtime error:' "$W/repro_$r.log"; then
        ok "repro $r survives ($(grep -c 'survived' "$W/repro_$r.log") clean run)"
    else
        bad "repro $r (exit $rc)"
        grep -m1 -A8 -E 'ERROR: AddressSanitizer|runtime error:' "$W/repro_$r.log" | sed 's/^/         /'
        tail -5 "$W/repro_$r.log" | sed 's/^/         /'
    fi
done

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
printf -- '-- %d passed, %d failed --\n' "$PASS" "$FAIL"
if [ "$FAIL" -eq 0 ]; then
    echo "ok"
    exit 0
fi
echo "FAIL"
exit 1
