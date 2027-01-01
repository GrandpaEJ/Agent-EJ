#!/usr/bin/env bash
# jar_to_dex: native JVM .class -> smali -> DEX bridge (Phase 1b of the native
# tools roadmap).  Builds the classfile modules with ASan+UBSan, assembles a
# smali fixture to DEX, converts DEX -> JAR (dex_to_jar), converts that JAR
# back to DEX (jar_to_dex), converts again and validates structure + behaviour
# (runs the class on the JVM when a JDK is present).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${CLASSFILE_WORK:-/tmp/opencode/classfile-work}/j2d.$$"
CC="${CC:-cc}"
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

cat > "$WORK/driver.c" <<'EOF'
#include "classfile.h"
#include "formats.h"
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    if (!strcmp(argv[1], "j2d")) return jar_to_dex(argv[2], argv[3], NULL, 0) == 0 ? 0 : 1;
    if (!strcmp(argv[1], "d2j")) return dex_to_jar(argv[2], argv[3]) == 0 ? 0 : 1;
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
    "$ROOT"/src/classfile/*.c "$ROOT"/src/android/dex/*.c \
    "$ROOT"/src/android/smali/*.c "$ROOT"/src/formats/zip/*.c \
    "$ROOT"/src/crypto/sha1.c "$ROOT"/src/crypto/sha256.c \
    >"$WORK/cc.log" 2>&1
rc=$?
set -e
if [ $rc -ne 0 ]; then
    echo "FAIL: classfile build failed"; tail -20 "$WORK/cc.log"; exit 1
fi
export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"

SRC="$WORK/src"
mkdir -p "$SRC/com/ej"
cat > "$SRC/com/ej/J2D.smali" <<'SMALI'
.class public Lcom/ej/J2D;
.super Ljava/lang/Object;
.source "J2D.java"

.field public static base:I

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method public static add(II)I
    .registers 4
    add-int v0, p0, p1
    mul-int/lit8 v1, v0, 0x3
    sub-int v2, v1, p0
    return v2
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

.method public static catchIt(I)I
    .registers 3
    :ts
    const/16 v0, 0x64
    div-int v1, v0, p0
    return v1
    :te
    .catch Ljava/lang/ArithmeticException; {:ts .. :te} :hand
    :hand
    move-exception v0
    const/4 v1, -0x1
    return v1
.end method

.method public static strMeth(Ljava/lang/String;)Ljava/lang/String;
    .registers 3
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "v="
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p0}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, "!"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    return-object v0
.end method

.method public static arr()[I
    .registers 4
    const/4 v0, 0x3
    new-array v1, v0, [I
    const/4 v2, 0x0
    const/4 v3, 0x7
    aput v3, v1, v2
    return-object v1
.end method

.method public static wide(JDF)J
    .registers 9
    add-long/2addr p0, p0
    double-to-long v0, p2
    add-long/2addr p0, v0
    float-to-long v0, p4
    add-long/2addr p0, v0
    return-wide p0
.end method

.method public static main([Ljava/lang/String;)V
    .registers 6
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/16 v1, 0x2
    const/16 v2, 0x3
    invoke-static {v1, v2}, Lcom/ej/J2D;->add(II)I
    move-result v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/16 v1, 0xa
    invoke-static {v1}, Lcom/ej/J2D;->loop(I)I
    move-result v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const/4 v1, 0x0
    invoke-static {v1}, Lcom/ej/J2D;->catchIt(I)I
    move-result v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(I)V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v1, "ab"
    invoke-static {v1}, Lcom/ej/J2D;->strMeth(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v0, v3}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
SMALI

FAIL=0
ok() { echo "  ok   - $1"; }
fail() { FAIL=$((FAIL+1)); echo "  FAIL - $1"; }

"$WORK/driver" asm "$SRC" "$WORK/a.dex" || { echo "FAIL: smali_assemble failed"; exit 1; }
"$WORK/driver" d2j "$WORK/a.dex" "$WORK/a.jar" || { echo "FAIL: dex_to_jar failed"; exit 1; }
"$WORK/driver" j2d "$WORK/a.jar" "$WORK/b.dex" || { echo "FAIL: jar_to_dex failed"; exit 1; }
[ -s "$WORK/b.dex" ] && ok "dex written" || fail "dex missing"
"$WORK/driver" d2j "$WORK/b.dex" "$WORK/b.jar" || { echo "FAIL: second dex_to_jar failed"; exit 1; }
[ -s "$WORK/b.jar" ] && ok "jar written" || fail "jar missing"

python3 - "$WORK/b.dex" "$WORK/b.jar" "$WORK/out" <<'PY' && ok "round-trip structure valid" || fail "structure validation"
import os, struct, sys, zipfile
dex, jar, out = sys.argv[1], sys.argv[2], sys.argv[3]
raw = open(dex, "rb").read()
assert raw[:4] == b"dex\n", raw[:8]
z = zipfile.ZipFile(jar)
names = set(z.namelist())
assert "com/ej/J2D.class" in names, names
data = z.read("com/ej/J2D.class")
assert data[:4] == b"\xca\xfe\xba\xbe", "bad magic"
major = struct.unpack(">H", data[6:8])[0]
assert major == 49, major
for want in (b"<init>", b"add", b"loop", b"catchIt", b"strMeth", b"arr",
             b"wide", b"main", b"ArithmeticException", b"StringBuilder"):
    assert want in data, want
os.makedirs(out, exist_ok=True)
for n in names:
    p = os.path.join(out, n)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(z.read(n))
PY

# Single .class file input (not a JAR)
python3 - "$WORK/b.jar" "$WORK/J2D.class" <<'PY'
import sys, zipfile
open(sys.argv[2], "wb").write(zipfile.ZipFile(sys.argv[1]).read("com/ej/J2D.class"))
PY
"$WORK/driver" j2d "$WORK/J2D.class" "$WORK/single.dex" >/dev/null 2>&1 \
    && [ -s "$WORK/single.dex" ] && ok "single class input" || fail "single class input"

# Error handling
"$WORK/driver" j2d "$WORK/nope.jar" "$WORK/nope.dex" >/dev/null 2>&1 \
    && fail "missing jar accepted" || ok "missing jar rejected"
printf 'not a jar or class' > "$WORK/bad.bin"
"$WORK/driver" j2d "$WORK/bad.bin" "$WORK/bad.dex" >/dev/null 2>&1 \
    && fail "bad input accepted" || ok "bad input rejected"

# Behaviour check on the JVM when a JDK is present
JAVA=""
for cand in java "$HOME/.local/opt/jdk-21/bin/java" /usr/lib/jvm/default/bin/java; do
    if command -v "$cand" >/dev/null 2>&1 || [ -x "$cand" ]; then JAVA="$cand"; break; fi
done
if [ -n "$JAVA" ]; then
    if "$JAVA" -cp "$WORK/out" -Xverify:all com.ej.J2D > "$WORK/run.txt" 2>"$WORK/run.err"; then
        printf '13\n81\n-1\nv=ab!\n' > "$WORK/expect.txt"
        if diff -q "$WORK/expect.txt" "$WORK/run.txt" >/dev/null; then
            ok "runtime output matches"
        else
            fail "runtime output differs: $(tr '\n' ' ' < "$WORK/run.txt")"
        fi
    else
        fail "jvm verify/run failed: $(head -2 "$WORK/run.err")"
    fi
else
    echo "  skip - java not available"
fi

[ $FAIL -eq 0 ] && echo "test_jar_to_dex: OK" || { echo "test_jar_to_dex: $FAIL failures"; exit 1; }
