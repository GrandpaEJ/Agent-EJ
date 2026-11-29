#!/usr/bin/env bash
# Builds tests/test_dex_analysis.c against the native DEX reader in a scratch
# directory and runs it.  A tiny smali fixture is assembled with the existing
# ./agent-ej binary when present; otherwise only the malformed-input tests run.
set -eu

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="/tmp/opencode/dexan-work/run-$$"
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
CFLAGS="-std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -I$ROOT/include -I$ROOT/src/android/dex"

$CC $CFLAGS -o "$WORK/test_dex_analysis" \
    "$ROOT/tests/test_dex_analysis.c" \
    "$ROOT/src/android/dex/format_dex_parse.c" \
    "$ROOT/src/android/dex/format_dex_guard.c" \
    "$ROOT/src/android/dex/format_dex_stats.c" \
    "$ROOT/src/android/dex/format_dex_refs.c" \
    "$ROOT/src/android/dex/format_dex_diff.c"

# The tool wrapper is wired by the lead; still make sure it compiles here.
$CC $CFLAGS -I"$ROOT/src/android/smali" -I"$ROOT/src/android/arsc" \
    -I"$ROOT/vendor/cJSON" -fsyntax-only "$ROOT/src/tools/tool_dex_analysis.c"

A=""
B=""
if [ -x "$ROOT/agent-ej" ]; then
    mkdir -p "$WORK/a/com/example" "$WORK/b/com/example"
    cat > "$WORK/a/com/example/Foo.smali" <<'SMALI'
.class public Lcom/example/Foo;
.super Ljava/lang/Object;

.field public static greeting:Ljava/lang/String;

.method public constructor <init>()V
    .locals 0
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method public static add(II)I
    .locals 1
    add-int v0, p0, p1
    return v0
.end method

.method public static caller()V
    .locals 2
    const/4 v0, 0x1
    const/4 v1, 0x2
    invoke-static {v0, v1}, Lcom/example/Foo;->add(II)I
    return-void
.end method
SMALI
    cat > "$WORK/b/com/example/Foo.smali" <<'SMALI'
.class public Lcom/example/Foo;
.super Ljava/lang/Object;

.field public count:I

.method public constructor <init>()V
    .locals 0
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method public static add(II)I
    .locals 1
    add-int v0, p0, p1
    return v0
.end method

.method public static sub(II)I
    .locals 1
    sub-int v0, p0, p1
    return v0
.end method

.method public static caller()V
    .locals 2
    nop
    const/4 v0, 0x1
    const/4 v1, 0x2
    invoke-static {v0, v1}, Lcom/example/Foo;->add(II)I
    return-void
.end method
SMALI
    if "$ROOT/agent-ej" tool smali_assemble src_dir="$WORK/a" out_dex="$WORK/a.dex" >/dev/null 2>&1; then
        A="$WORK/a.dex"
    fi
    if "$ROOT/agent-ej" tool smali_assemble src_dir="$WORK/b" out_dex="$WORK/b.dex" >/dev/null 2>&1; then
        B="$WORK/b.dex"
    fi
else
    echo "note: ./agent-ej not present; running malformed-input tests only" >&2
fi

set --
if [ -n "$A" ] && [ -n "$B" ]; then
    set -- "$A" "$B"
elif [ -n "$A" ]; then
    set -- "$A"
fi

if command -v valgrind >/dev/null 2>&1; then
    valgrind --quiet --error-exitcode=99 --leak-check=full \
        --errors-for-leak-kinds=definite "$WORK/test_dex_analysis" "$@"
else
    "$WORK/test_dex_analysis" "$@"
fi
