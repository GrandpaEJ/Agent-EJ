#!/usr/bin/env bash
# decompile_java: native DEX -> Java source decompiler (Phase 2 of the native
# tools roadmap).  Builds the decompile + classfile modules with ASan+UBSan,
# assembles a smali fixture to DEX, decompiles it to Java, then compiles and
# runs the result on the JVM (when a JDK is present) and compares the output.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${DECOMPILE_WORK:-/tmp/opencode/decompile-work}/test.$$"
CC="${CC:-cc}"
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

cat > "$WORK/driver.c" <<'EOF'
#include "decompile.h"
#include "formats.h"
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    if (!strcmp(argv[1], "dc")) {
        char report[192] = "";
        int rc = decompile_dex(argv[2], argv[3], report, sizeof(report));
        printf("%s|%s\n", report, rc == 0 ? "ok" : dc_last_error());
        return rc == 0 ? 0 : 1;
    }
    if (!strcmp(argv[1], "asm")) return smali_assemble(argv[2], argv[3]) == 0 ? 0 : 1;
    return 3;
}
EOF

CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700
        -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
        -Wall -Wextra -Wno-sign-compare
        -I"$ROOT/include" -I"$ROOT/vendor/cJSON"
        -I"$ROOT/src/android/smali" -I"$ROOT/src/android/arsc"
        -I"$ROOT/src/formats/zip" -I"$ROOT/src/classfile"
        -I"$ROOT/src/android/dex")
set +e
"$CC" "${CFLAGS[@]}" -o "$WORK/driver" "$WORK/driver.c" \
    "$ROOT"/src/decompile/*.c "$ROOT"/src/classfile/*.c \
    "$ROOT"/src/android/dex/*.c "$ROOT"/src/android/smali/*.c \
    "$ROOT"/src/formats/zip/*.c "$ROOT"/src/crypto/sha1.c "$ROOT"/src/crypto/sha256.c \
    >"$WORK/cc.log" 2>&1
rc=$?
set -e
if [ $rc -ne 0 ]; then
    echo "FAIL: decompile build failed"; tail -20 "$WORK/cc.log"; exit 1
fi
export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"

SRC="$WORK/src"
mkdir -p "$SRC/dc"
cat > "$SRC/dc/Fixture.smali" <<'SMALI'
.class public Ldc/Fixture;
.super Ljava/lang/Object;
.source "Fixture.java"

.field public static counter:I = 0x7

.field public v:I

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method public constructor <init>(I)V
    .registers 2
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    if-gez p1, :pos
    neg-int p1, p1
    :pos
    iput p1, p0, Ldc/Fixture;->v:I
    return-void
.end method

.method public static add(II)I
    .registers 3
    add-int v0, p0, p1
    return v0
.end method

.method public static loop(I)I
    .registers 5
    const/4 v0, 0x0
    const/4 v1, 0x0
    :loop
    if-ge v0, p0, :done
    mul-int/lit8 v2, v0, 0x2
    rem-int/lit8 v3, v0, 0x3
    sub-int/2addr v2, v3
    add-int/2addr v1, v2
    add-int/lit8 v0, v0, 0x1
    goto :loop
    :done
    return v1
.end method

.method public static classify(I)Ljava/lang/String;
    .registers 2
    packed-switch p0, :table
    const-string v0, "big"
    return-object v0
    :zero
    const-string v0, "zero"
    return-object v0
    :one
    const-string v0, "one"
    return-object v0
    :table
    .packed-switch 0x0
        :zero
        :one
    .end packed-switch
.end method

.method public static div(I)I
    .registers 3
    :ts
    const/16 v0, 0x64
    div-int v1, v0, p0
    return v1
    :te
    .catch Ljava/lang/ArithmeticException; {:ts .. :te} :handler
    :handler
    move-exception v0
    const/4 v1, -0x1
    return v1
.end method

.method public static arr()[I
    .registers 5
    const/4 v0, 0x3
    new-array v1, v0, [I
    const/4 v2, 0x0
    const/4 v3, 0x7
    aput v3, v1, v2
    return-object v1
.end method

.method public static text(Ljava/lang/String;)Ljava/lang/String;
    .registers 3
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "v="
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p0}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    return-object v0
.end method

.method public static main([Ljava/lang/String;)V
    .registers 8
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/16 v1, 0x2
    const/16 v2, 0x3
    invoke-static {v1, v2}, Ldc/Fixture;->add(II)I
    move-result v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/16 v1, 0xa
    invoke-static {v1}, Ldc/Fixture;->loop(I)I
    move-result v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/4 v1, 0x0
    invoke-static {v1}, Ldc/Fixture;->classify(I)Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/4 v1, 0x1
    invoke-static {v1}, Ldc/Fixture;->classify(I)Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/4 v1, 0x5
    invoke-static {v1}, Ldc/Fixture;->classify(I)Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/4 v1, 0x4
    invoke-static {v1}, Ldc/Fixture;->div(I)I
    move-result v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/4 v1, 0x0
    invoke-static {v1}, Ldc/Fixture;->div(I)I
    move-result v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-static {}, Ldc/Fixture;->arr()[I
    move-result-object v3
    const/4 v1, 0x0
    aget v2, v3, v1
    invoke-virtual {v0, v2}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v1, "ab"
    invoke-static {v1}, Ldc/Fixture;->text(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    sget v1, Ldc/Fixture;->counter:I
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    new-instance v1, Ldc/Fixture;
    const/4 v2, -0x5
    invoke-direct {v1, v2}, Ldc/Fixture;-><init>(I)V
    iget v2, v1, Ldc/Fixture;->v:I
    invoke-virtual {v0, v2}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    sget-object v1, Ldc/Color;->B:Ldc/Color;
    invoke-virtual {v1}, Ldc/Color;->nameLen()I
    move-result v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(I)V
    return-void
.end method
SMALI

cat > "$SRC/dc/Color.smali" <<'SMALI'
.class public final enum Ldc/Color;
.super Ljava/lang/Enum;

.field public static final enum A:Ldc/Color;

.field public static final enum B:Ldc/Color;

.field private static final synthetic $VALUES:[Ldc/Color;

.method static constructor <clinit>()V
    .registers 3
    new-instance v0, Ldc/Color;
    const-string v1, "A"
    const/4 v2, 0x0
    invoke-direct {v0, v1, v2}, Ldc/Color;-><init>(Ljava/lang/String;I)V
    sput-object v0, Ldc/Color;->A:Ldc/Color;
    new-instance v0, Ldc/Color;
    const-string v1, "B"
    const/4 v2, 0x1
    invoke-direct {v0, v1, v2}, Ldc/Color;-><init>(Ljava/lang/String;I)V
    sput-object v0, Ldc/Color;->B:Ldc/Color;
    const/4 v0, 0x2
    new-array v0, v0, [Ldc/Color;
    sget-object v1, Ldc/Color;->A:Ldc/Color;
    const/4 v2, 0x0
    aput-object v1, v0, v2
    sget-object v1, Ldc/Color;->B:Ldc/Color;
    const/4 v2, 0x1
    aput-object v1, v0, v2
    sput-object v0, Ldc/Color;->$VALUES:[Ldc/Color;
    return-void
.end method

.method private constructor <init>(Ljava/lang/String;I)V
    .registers 3
    invoke-direct {p0, p1, p2}, Ljava/lang/Enum;-><init>(Ljava/lang/String;I)V
    return-void
.end method

.method public static values()[Ldc/Color;
    .registers 1
    sget-object v0, Ldc/Color;->$VALUES:[Ldc/Color;
    invoke-virtual {v0}, [Ldc/Color;->clone()Ljava/lang/Object;
    move-result-object v0
    check-cast v0, [Ldc/Color;
    return-object v0
.end method

.method public static valueOf(Ljava/lang/String;)Ldc/Color;
    .registers 2
    const-class v0, Ldc/Color;
    invoke-static {v0, p0}, Ljava/lang/Enum;->valueOf(Ljava/lang/Class;Ljava/lang/String;)Ljava/lang/Enum;
    move-result-object p0
    check-cast p0, Ldc/Color;
    return-object p0
.end method

.method public nameLen()I
    .registers 2
    invoke-virtual {p0}, Ldc/Color;->name()Ljava/lang/String;
    move-result-object v0
    invoke-virtual {v0}, Ljava/lang/String;->length()I
    move-result v0
    return v0
.end method

SMALI

FAIL=0
ok() { echo "  ok   - $1"; }
fail() { FAIL=$((FAIL+1)); echo "  FAIL - $1"; }

"$WORK/driver" asm "$SRC" "$WORK/fixture.dex" || { echo "FAIL: smali_assemble failed"; exit 1; }
"$WORK/driver" dc "$WORK/fixture.dex" "$WORK/out" > "$WORK/dc.txt" || true
grep -q "ok$" "$WORK/dc.txt" && ok "decompile run: $(cat "$WORK/dc.txt")" || fail "decompile failed: $(cat "$WORK/dc.txt")"
[ -s "$WORK/out/dc/Fixture.java" ] && ok "class file written" || fail "java file missing"

grep -q "class Fixture" "$WORK/out/dc/Fixture.java" \
    && grep -q "int add(int p0, int p1)" "$WORK/out/dc/Fixture.java" \
    && grep -q "packed-switch\|switch (" "$WORK/out/dc/Fixture.java" \
    && ok "source structure" || fail "source missing expected members"
grep -q "ArithmeticException" "$WORK/out/dc/Fixture.java" && ok "catch translated" || fail "no catch"
grep -q "super();" "$WORK/out/dc/Fixture.java" \
    && ok "branched constructor hoists super()" || fail "constructor super() missing"
grep -q "enum Color" "$WORK/out/dc/Color.java" && grep -q "A, B;" "$WORK/out/dc/Color.java" \
    && ok "enum class emitted" || fail "enum not emitted"
grep -q "static Color values()" "$WORK/out/dc/Color.java" \
    && fail "synthetic enum members emitted" || ok "synthetic enum members skipped"

# multi-dex APK input
mkdir -p "$SRC/extra"
cat > "$SRC/extra/Extra.smali" <<'SMALI'
.class public Ldc/Extra;
.super Ljava/lang/Object;

.method public static twice(I)I
    .registers 2
    mul-int/lit8 v0, p0, 0x2
    return v0
.end method
SMALI
if "$WORK/driver" asm "$SRC/extra" "$WORK/extra.dex"; then
    if python3 -c "import sys, zipfile; z = zipfile.ZipFile(sys.argv[1], 'w'); z.write(sys.argv[2], 'classes.dex'); z.write(sys.argv[3], 'classes2.dex'); z.close()" "$WORK/app.apk" "$WORK/fixture.dex" "$WORK/extra.dex" 2>"$WORK/zip.log"; then
        "$WORK/driver" dc "$WORK/app.apk" "$WORK/outapk" > "$WORK/dc_apk.txt" || true
        grep -q "2 dex" "$WORK/dc_apk.txt" && ok "apk report: $(cat "$WORK/dc_apk.txt")" || fail "apk report: $(cat "$WORK/dc_apk.txt")"
        [ -s "$WORK/outapk/dc/Extra.java" ] && [ -s "$WORK/outapk/dc/Color.java" ] \
            && ok "apk multi-dex classes written" || fail "apk classes missing"
    else
        fail "cannot build fixture apk: $(head -2 "$WORK/zip.log")"
    fi
else
    fail "extra fixture assemble failed"
fi

# error handling
"$WORK/driver" dc "$WORK/nope.dex" "$WORK/o2" >/dev/null 2>&1 && fail "missing dex accepted" || ok "missing dex rejected"
printf 'not a dex' > "$WORK/bad.dex"
"$WORK/driver" dc "$WORK/bad.dex" "$WORK/o3" >/dev/null 2>&1 && fail "bad dex accepted" || ok "bad dex rejected"

JAVAC=""; JAVA=""
for cand in javac "$HOME/.local/opt/jdk-21/bin/javac" /usr/lib/jvm/default/bin/javac; do
    if command -v "$cand" >/dev/null 2>&1 || [ -x "$cand" ]; then JAVAC="$cand"; break; fi
done
for cand in java "$HOME/.local/opt/jdk-21/bin/java" /usr/lib/jvm/default/bin/java; do
    if command -v "$cand" >/dev/null 2>&1 || [ -x "$cand" ]; then JAVA="$cand"; break; fi
done
if [ -n "$JAVAC" ] && [ -n "$JAVA" ]; then
    mkdir -p "$WORK/cls"
    if "$JAVAC" -d "$WORK/cls" "$WORK/out/dc/Fixture.java" "$WORK/out/dc/Color.java" > "$WORK/javac.log" 2>&1; then
        ok "javac compiles decompiled source"
    else
        fail "javac failed: $(head -3 "$WORK/javac.log")"
    fi
    if "$JAVA" -cp "$WORK/cls" dc.Fixture > "$WORK/run.txt" 2>"$WORK/run.err"; then
        printf '5\n81\nzero\none\nbig\n25\n-1\n7\nv=ab\n7\n5\n1\n' > "$WORK/expect.txt"
        diff -q "$WORK/expect.txt" "$WORK/run.txt" >/dev/null \
            && ok "runtime output matches" \
            || fail "runtime differs: $(tr '\n' ' ' < "$WORK/run.txt")"
    else
        fail "jvm run failed: $(head -2 "$WORK/run.err")"
    fi
else
    echo "  skip - javac/java not available"
fi

[ $FAIL -eq 0 ] && echo "test_decompile: OK" || { echo "test_decompile: $FAIL failures"; exit 1; }
