#!/usr/bin/env bash
# Builds tests/test_dex_analysis.c against the native DEX reader in a scratch
# directory and runs it.  A tiny smali fixture is assembled with the existing
# ./agent-ej binary when present; a 12-class fixture then exercises
# execute_dex_refs in all modes under ASan/UBSan (refs borrows the image).
# Without ./agent-ej only the malformed-input tests run.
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

    # A deliberately larger fixture: dex_refs borrows the image for the whole
    # query lifetime, so one or two classes can mask a premature free.
    mkdir -p "$WORK/many/com/example"
    i=0
    while [ "$i" -lt 12 ]; do
        cat > "$WORK/many/com/example/C$i.smali" <<SMALI
.class public Lcom/example/C$i;
.super Ljava/lang/Object;

.field public static greeting:Ljava/lang/String;

.method public static greet(I)Ljava/lang/String;
    .locals 1
    const-string v0, "greeting-$i"
    return-object v0
.end method

.method public static caller()V
    .locals 1
    const/4 v0, 0x1
    invoke-static {v0}, Lcom/example/C$i;->greet(I)Ljava/lang/String;
    move-result-object v0
    return-void
.end method
SMALI
        i=$((i + 1))
    done
    if ! "$ROOT/agent-ej" tool smali_assemble src_dir="$WORK/many" \
            out_dex="$WORK/many.dex" >/dev/null 2>&1; then
        echo "FAIL: could not assemble the 12-class dex_refs fixture" >&2
        exit 1
    fi
    TOOL_DEX="$WORK/many.dex"
else
    TOOL_DEX=""
    echo "note: ./agent-ej not present; running malformed-input tests only" >&2
fi

# Regression for the refs-context lifetime bug: execute_dex_refs used to free
# the image immediately after dex_refs_open(), then read code items during
# find/callers/callees queries.  Build the real tool wrapper with ASan/UBSan
# and require every mode to return parseable JSON.
if [ -n "$TOOL_DEX" ]; then
    cat > "$WORK/tool_refs_test.c" <<'CEOF'
#include "tools_internal.h"
#include "formats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *execute_dex_refs(cJSON *args);

static int run(cJSON *a) {
    char *j = execute_dex_refs(a);
    cJSON *p = j ? cJSON_Parse(j) : NULL;
    int bad = p == NULL;
    if (bad) {
        fprintf(stderr, "dex_refs returned invalid JSON: %s\n", j ? j : "(null)");
    } else {
        printf("%s\n", j);
    }
    cJSON_Delete(p);
    free(j);
    return bad;
}

int main(int argc, char **argv) {
    (void)argc;
    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "path", argv[1]);
    cJSON_AddStringToObject(a, "find", "greet");
    cJSON_AddNumberToObject(a, "limit", 100);
    int bad = run(a);
    cJSON_Delete(a);

    a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "path", argv[1]);
    cJSON_AddStringToObject(a, "method",
                            "Lcom/example/C0;->greet(I)Ljava/lang/String;");
    bad |= run(a);
    cJSON_Delete(a);

    a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "path", argv[1]);
    cJSON_AddStringToObject(a, "class", "Lcom/example/C0;");
    bad |= run(a);
    cJSON_Delete(a);

    a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "path", argv[1]);
    bad |= run(a);              /* early-return path must also be leak-free */
    cJSON_Delete(a);
    return bad;
}
CEOF
    cat > "$WORK/tool_refs_zip_stubs.c" <<'CEOF'
#include "formats.h"
zip_archive *zip_open(const char *p) { (void)p; return 0; }
void zip_close(zip_archive *z) { (void)z; }
int zip_get_num_entries(zip_archive *z) { (void)z; return 0; }
const char *zip_get_entry_name(zip_archive *z, int i) { (void)z; (void)i; return 0; }
void *zip_extract_entry(zip_archive *z, int i, size_t *n) { (void)z; (void)i; (void)n; return 0; }
CEOF
    $CC -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -Wall -Wextra \
        -fsanitize=address,undefined -fno-sanitize-recover=all \
        -fno-omit-frame-pointer \
        -I"$ROOT/include" -I"$ROOT/src/android/dex" \
        -I"$ROOT/src/android/smali" -I"$ROOT/src/android/arsc" \
        -I"$ROOT/vendor/cJSON" \
        -o "$WORK/tool_refs_test" \
        "$WORK/tool_refs_test.c" "$WORK/tool_refs_zip_stubs.c" \
        "$ROOT/src/tools/tool_dex_analysis.c" \
        "$ROOT/vendor/cJSON/cJSON.c" \
        "$ROOT/src/android/dex/format_dex_parse.c" \
        "$ROOT/src/android/dex/format_dex_guard.c" \
        "$ROOT/src/android/dex/format_dex_stats.c" \
        "$ROOT/src/android/dex/format_dex_refs.c" \
        "$ROOT/src/android/dex/format_dex_diff.c"
    ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:allocator_may_return_null=1 \
    UBSAN_OPTIONS=halt_on_error=1 \
        "$WORK/tool_refs_test" "$TOOL_DEX" >"$WORK/tool_refs.log" 2>&1 || {
        cat "$WORK/tool_refs.log" >&2
        echo "FAIL: dex_refs 12-class lifetime regression" >&2
        exit 1
    }
    grep -q '"query":"greet"' "$WORK/tool_refs.log"
    grep -q '"callers"' "$WORK/tool_refs.log"
    grep -q '"callees"' "$WORK/tool_refs.log"
    echo "ok - dex_refs 12-class callers/find/callees under ASan/UBSan"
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
