#!/usr/bin/env bash
# dex_to_jar: native smali -> JVM classfile bridge (Phase 1 of the native tools
# roadmap).  Builds the classfile modules with ASan+UBSan, assembles a smali
# fixture to DEX, converts it to a JAR and validates the class files (magic,
# entries, and javap when a JDK is present).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${CLASSFILE_WORK:-/tmp/opencode/classfile-work}/test.$$"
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
    if (!strcmp(argv[1], "jar")) return dex_to_jar(argv[2], argv[3]) == 0 ? 0 : 1;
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
    "$ROOT"/src/android/smali/*.c "$ROOT"/src/formats/zip/*.c "$ROOT"/src/crypto/sha1.c "$ROOT"/src/crypto/sha256.c \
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
cat > "$SRC/com/ej/Fixture.smali" <<'SMALI'
.class public Lcom/ej/Fixture;
.super Ljava/lang/Object;
.source "Fixture.java"
.implements Ljava/lang/Runnable;

.field public static final LIMIT:I = 0x10
.field public static final NAME:Ljava/lang/String; = "fixture"
.field public static counter:I

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method public static add(II)I
    .registers 4
    add-int v0, p0, p1
    mul-int/lit8 v1, v0, 0x3
    sub-int/2addr v1, p0
    return v1
.end method

.method public static loop(I)I
    .registers 5
    const/4 v0, 0x0
    const/4 v1, 0x0
    :goto_2
    if-ge v0, p0, :done
    mul-int/lit8 v2, v0, 0x2
    rem-int/lit8 v3, v0, 0x3
    sub-int/2addr v2, v3
    add-int/2addr v1, v2
    add-int/lit8 v0, v0, 0x1
    goto :goto_2
    :done
    return v1
.end method

.method public static switcher(I)I
    .registers 2
    packed-switch p0, :table
    const/4 v0, -0x1
    return v0
    :case0
    const/16 v0, 0x64
    return v0
    :case1
    const/16 v0, 0x65
    return v0
    :table
    .packed-switch 0x0
        :case0
        :case1
    .end packed-switch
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

.method public static guard(I)I
    .registers 3
    :try_start
    const/16 v0, 0x64
    div-int v1, v0, p0
    return v1
    :try_end
    .catch Ljava/lang/ArithmeticException; {:try_start .. :try_end} :handler
    return-void
    :handler
    move-exception v0
    const/4 v1, -0x1
    return v1
.end method

.method public static arrays(I)[I
    .registers 4
    new-array v0, p0, [I
    const/4 v1, 0x0
    const/4 v2, 0x7
    aput v2, v0, v1
    const/4 v2, 0x9
    const/4 v3, 0x1
    aput v2, v0, v3
    return-object v0
.end method

.method public static text()Ljava/lang/String;
    .registers 2
    const-string v0, "hello \n world"
    invoke-virtual {v0}, Ljava/lang/String;->trim()Ljava/lang/String;
    move-result-object v0
    return-object v0
.end method

.method public run()V
    .registers 1
    return-void
.end method
SMALI

FAIL=0
ok() { echo "  ok   - $1"; }
fail() { FAIL=$((FAIL+1)); echo "  FAIL - $1"; }

"$WORK/driver" asm "$SRC" "$WORK/fixture.dex" || { echo "FAIL: smali_assemble failed"; exit 1; }
"$WORK/driver" jar "$WORK/fixture.dex" "$WORK/fixture.jar" || { echo "FAIL: dex_to_jar failed"; exit 1; }
[ -s "$WORK/fixture.jar" ] && ok "jar written" || fail "jar missing"

python3 - "$WORK/fixture.jar" "$WORK/out" <<'PY' && ok "class entries valid" || fail "class validation"
import os, struct, sys, zipfile
jar, out = sys.argv[1], sys.argv[2]
z = zipfile.ZipFile(jar)
names = set(z.namelist())
assert "com/ej/Fixture.class" in names, names
data = z.read("com/ej/Fixture.class")
assert data[:4] == b"\xca\xfe\xba\xbe", "bad magic"
minor, major = struct.unpack(">HH", data[4:8])
assert major == 49, major
cp_count = struct.unpack(">H", data[8:10])[0]
assert cp_count > 10
os.makedirs(out, exist_ok=True)
for n in names:
    p = os.path.join(out, n)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(z.read(n))
raw = data
for want in (b"<init>", b"add", b"loop", b"switcher", b"wide", b"guard",
             b"arrays", b"text", b"run", b"ArithmeticException", b"LIMIT", b"NAME"):
    assert want in raw, want
PY

# javap (optional but standard on dev machines): must parse every method
JAVAP=""
for cand in javap "$HOME/.local/opt/jdk-21/bin/javap" /usr/lib/jvm/default/bin/javap; do
    if command -v "$cand" >/dev/null 2>&1 || [ -x "$cand" ]; then JAVAP="$cand"; break; fi
done
if [ -n "$JAVAP" ]; then
    if "$JAVAP" -p -c "$WORK/out/com/ej/Fixture.class" > "$WORK/javap.txt" 2>"$WORK/javap.err" \
        && [ ! -s "$WORK/javap.err" ]; then
        ok "javap parses class"
    else
        fail "javap rejected class: $(head -2 "$WORK/javap.err")"
    fi
    for m in "static int add(int, int)" "static int loop(int)" "static int switcher(int)" \
             "public static java.lang.String text()" "public void run()"; do
        grep -qF "$m" "$WORK/javap.txt" && ok "method $m" || fail "missing method $m"
    done
    grep -qF "tableswitch" "$WORK/javap.txt" && ok "switch translated" || fail "no tableswitch"
    grep -qF "Exception table" "$WORK/javap.txt" && ok "try/catch table" || fail "no exception table"
    "$JAVAP" -v -p "$WORK/out/com/ej/Fixture.class" > "$WORK/javapv.txt" 2>/dev/null || true
    grep -qF "ConstantValue" "$WORK/javapv.txt" && ok "field ConstantValue" || fail "no ConstantValue"
else
    echo "  skip - javap not available"
fi

# Error handling: missing input and bad dex must fail without crashing
"$WORK/driver" jar "$WORK/nope.dex" "$WORK/nope.jar" >/dev/null 2>&1 && fail "missing dex accepted" || ok "missing dex rejected"
printf 'not a dex' > "$WORK/bad.dex"
"$WORK/driver" jar "$WORK/bad.dex" "$WORK/bad.jar" >/dev/null 2>&1 && fail "bad dex accepted" || ok "bad dex rejected"

[ $FAIL -eq 0 ] && echo "test_dex_to_jar: OK" || { echo "test_dex_to_jar: $FAIL failures"; exit 1; }
