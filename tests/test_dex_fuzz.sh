#!/usr/bin/env bash
# Deterministic ASan/UBSan fuzz/robustness test for the native DEX reader and
# the analysis layer (dex_stats / dex_refs / dex_diff).
#
# It builds tests/fuzz_dex.c in a scratch directory, assembles a tiny real DEX
# with the existing agent-ej binary when available, and runs two 500-iteration
# campaigns with different PRNG seeds.  A third mode replays the embedded
# minimal crash reproducer; corpus mode and an optional FUZZ_DEX (APK or DEX)
# campaign are also exercised.
#
# Exit 0 only when every campaign, the corpus pass and the reproducer are
# clean.  A parser crash is a real finding and makes this test fail; the
# harness is forked per input so it reports several distinct findings instead
# of stopping at the first one.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${TMPDIR:-/tmp/opencode}/dexfuzz-work/run-$$"
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT INT TERM

CC_CMD_STR=${CC:-cc}
# CC may contain flags ("cc -fsanitize=..."); split it deliberately.
# shellcheck disable=SC2206
CC_CMD=($CC_CMD_STR)
CFLAGS=(
    -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g
    -Wall -Wextra -Werror
    -fsanitize=address,undefined -fno-sanitize-recover=all
    -fno-omit-frame-pointer
    -I"$ROOT/include" -I"$ROOT/src/android/dex"
    -I"$ROOT/src/android/smali" -I"$ROOT/src/android/arsc"
)

# Put the caller's options first and ours last: the fuzz contract needs
# leak checks on, UBSan fatal, and huge allocations returning NULL (the OOM
# reproducer exercises that error path).
ASAN_OPTS="detect_leaks=1:abort_on_error=1:allocator_may_return_null=1"
UBSAN_OPTS="halt_on_error=1:print_stacktrace=1"
if [ -n "${ASAN_OPTIONS:-}" ]; then ASAN_OPTS="$ASAN_OPTIONS:$ASAN_OPTS"; fi
if [ -n "${UBSAN_OPTIONS:-}" ]; then UBSAN_OPTS="$UBSAN_OPTIONS:$UBSAN_OPTS"; fi

HAVE_TIMEOUT=0
if command -v timeout >/dev/null 2>&1; then HAVE_TIMEOUT=1; fi

echo "== building fuzz_dex (ASan/UBSan) =="
if ! "${CC_CMD[@]}" "${CFLAGS[@]}" -o "$WORK/fuzz_dex" \
        "$ROOT/tests/fuzz_dex.c" \
        "$ROOT/tests/fuzz_dex_state.c" \
        "$ROOT/tests/fuzz_dex_mutate.c" \
        "$ROOT/tests/fuzz_dex_ops.c" \
        "$ROOT/tests/fuzz_dex_campaign.c" \
        "$ROOT/tests/fuzz_dex_corpus.c" \
        "$ROOT/tests/fuzz_dex_known.c" \
        "$ROOT/src/android/dex/format_dex_parse.c" \
        "$ROOT/src/android/dex/format_dex_guard.c" \
        "$ROOT/src/android/dex/format_dex_stats.c" \
        "$ROOT/src/android/dex/format_dex_refs.c" \
        "$ROOT/src/android/dex/format_dex_diff.c" \
        "$ROOT/src/android/dex/format_dex_output.c"; then
    echo "FAIL: fuzz_dex build failed"
    exit 1
fi
echo "build: ok ($WORK/fuzz_dex)"

# ---------------------------------------------------------------------------
# Fixture: one class with const-string / invoke / if / switch / try.
# ---------------------------------------------------------------------------
SEED=""
REAL_SEED=0
if [ -x "$ROOT/agent-ej" ]; then
    mkdir -p "$WORK/smali/com/example"
    cat > "$WORK/smali/com/example/Foo.smali" <<'SMALI'
.class public Lcom/example/Foo;
.super Ljava/lang/Object;

.field public static greeting:Ljava/lang/String;
.field public count:I

.method public constructor <init>()V
    .locals 0
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method public static pick(I)Ljava/lang/String;
    .locals 3
    const/4 v0, 0x1
    if-eqz p0, :zero
    const-string v1, "one"
    goto :out

    :zero
    const/4 v0, 0x0
    const-string v1, "zero"

    :out
    packed-switch v0, :pswitch_data_0
    :pswitch_0
    const-string v1, "default"

    :pswitch_1
    return-object v1

    :pswitch_data_0
    .packed-switch 0x0
        :pswitch_1
        :pswitch_0
    .end packed-switch
.end method

.method public static risky(I)I
    .locals 2
    :try_start
    div-int v0, p0, p0
    return v0
    :try_end
    .catch Ljava/lang/ArithmeticException; {:try_start .. :try_end} :handler
    :handler
    const/4 v0, 0x0
    return v0
.end method

.method public static caller()V
    .locals 2
    const/4 v0, 0x1
    const/4 v1, 0x2
    invoke-static {v0, v1}, Lcom/example/Foo;->pick(I)Ljava/lang/String;
    move-result-object v0
    return-void
.end method
SMALI
    if ( cd "$WORK" && "$ROOT/agent-ej" tool smali_assemble \
            src_dir="$WORK/smali" out_dex="$WORK/seed.dex" ) \
            >"$WORK/assemble.log" 2>&1 && [ -s "$WORK/seed.dex" ]; then
        SEED="$WORK/seed.dex"
        REAL_SEED=1
    else
        echo "note: ./agent-ej smali_assemble failed; trying a .dex from the tree" >&2
        sed -n '1,5p' "$WORK/assemble.log" >&2 || true
    fi
fi

if [ -z "$SEED" ]; then
    FOUND="$(find "$ROOT/apk" "$ROOT/tests" -type f -name '*.dex' \
        2>/dev/null | head -n 1 || true)"
    if [ -n "$FOUND" ]; then
        SEED="$FOUND"
        REAL_SEED=1
    fi
fi

if [ -n "$SEED" ]; then
    echo "seed: real DEX ($SEED, $(wc -c < "$SEED" | tr -d ' ') bytes)"
else
    echo "seed: synthetic (no agent-ej and no .dex found)"
fi

COMMON=(--iters 500 --time 10)
if [ -n "$SEED" ]; then COMMON+=(--input "$SEED"); fi

RCS=()

# ---------------------------------------------------------------------------
# One campaign, captured to a log.  Returns the harness exit code.
# ---------------------------------------------------------------------------
run_campaign() {
    label=$1
    shift
    log="$WORK/$label.log"
    echo "== $label: fuzz_dex $* =="
    if [ "$HAVE_TIMEOUT" = 1 ]; then
        ASAN_OPTIONS="$ASAN_OPTS" UBSAN_OPTIONS="$UBSAN_OPTS" \
            timeout 45 "$WORK/fuzz_dex" "$@" >"$log" 2>&1
    else
        ASAN_OPTIONS="$ASAN_OPTS" UBSAN_OPTIONS="$UBSAN_OPTS" \
            "$WORK/fuzz_dex" "$@" >"$log" 2>&1
    fi
    rc=$?
    cat "$log"
    echo "== $label: exit $rc =="
    RCS+=("$label:$rc")
    return "$rc"
}

# ---------------------------------------------------------------------------
# 1-2. Two deterministic mutation campaigns with different seeds.
# ---------------------------------------------------------------------------
run_campaign run_seed1 --seed 1 "${COMMON[@]}" || true
run_campaign run_seed2 --seed 2 "${COMMON[@]}" || true

# ---------------------------------------------------------------------------
# 3. Embedded regression reproducers (they must be rejected cleanly, not
#    crash).  Running them in their own process keeps any sanitizer trace
#    intact if the guard regresses.
# ---------------------------------------------------------------------------
run_campaign regression --repro || true

# ---------------------------------------------------------------------------
# 4. Corpus mode smoke test: a valid seed plus an empty file; no mutations.
#    (An empty file is a valid rejection case, not a crash.)
# ---------------------------------------------------------------------------
mkdir -p "$WORK/corpus"
if [ -n "$SEED" ]; then cp "$SEED" "$WORK/corpus/seed.dex"; fi
: > "$WORK/corpus/empty.bin"
run_campaign corpus --corpus "$WORK/corpus" --time 5 || true

# ---------------------------------------------------------------------------
# 5. Optional longer campaign against an APK/DEX supplied by the caller.
# ---------------------------------------------------------------------------
if [ -n "${FUZZ_DEX:-}" ] && [ -f "${FUZZ_DEX}" ]; then
    APKDEX="$WORK/fuzz_input.dex"
    if [ "$(head -c 4 "$FUZZ_DEX" 2>/dev/null | tr -d '\000')" = "dex" ]; then
        cp "$FUZZ_DEX" "$APKDEX"
    elif command -v unzip >/dev/null 2>&1 && \
         unzip -p "$FUZZ_DEX" classes.dex >"$APKDEX" 2>/dev/null && \
         [ -s "$APKDEX" ]; then
        :
    elif command -v python3 >/dev/null 2>&1 && \
         python3 - "$FUZZ_DEX" "$APKDEX" <<'PY' 2>/dev/null
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    open(sys.argv[2], "wb").write(z.read("classes.dex"))
PY
    then
        :
    else
        echo "note: FUZZ_DEX has no classes.dex; skipping APK campaign" >&2
        rm -f "$APKDEX"
    fi
    if [ -s "$APKDEX" ]; then
        run_campaign fuzz_dex_input --seed 3 --iters 2000 --time 30 \
            --input "$APKDEX" || true
    fi
elif [ -n "${FUZZ_DEX:-}" ]; then
    echo "note: FUZZ_DEX=$FUZZ_DEX is not a regular file; skipping" >&2
fi

# ---------------------------------------------------------------------------
# Summary.
# ---------------------------------------------------------------------------
FAILS=0
SUMMARY=""
for entry in "${RCS[@]}"; do
    label=${entry%%:*}
    rc=${entry#*:}
    SUMMARY="$SUMMARY $label=$rc"
    if [ "$rc" -ne 0 ]; then FAILS=$((FAILS + 1)); fi
done

echo "== summary =="
echo "seed source: $([ "$REAL_SEED" = 1 ] && echo real || echo synthetic)"
echo "subtests:$SUMMARY"
for log in "$WORK"/run_seed1.log "$WORK"/run_seed2.log; do
    [ -s "$log" ] && grep -h '^fuzz_dex: completed=' "$log" || true
done

if [ "$FAILS" -eq 0 ]; then
    echo "ok"
    exit 0
fi

echo "FAIL: $FAILS subtest(s) reported a crash or harness error"
if [ -s "$WORK/regression.log" ] && grep -q 'regression.*CRASH REPRODUCED' "$WORK/regression.log"; then
    echo "note: a parser guard regression was reproduced; check"
    echo "      parse_dex_strings/dex_free and the table readers in"
    echo "      format_dex_parse.c, plus format_dex_guard.c."
fi
exit 1
