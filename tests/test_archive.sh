#!/usr/bin/env bash
# Archive API/tool tests: TAR (ustar, PAX, GNU long names, hostile paths) and
# GZIP (multi-member, header flags, CRC/ISIZE).  Builds a scratch ASan+UBSan
# binary; never runs the project Makefile or overwrites ./agent-ej.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${ARCHIVE_WORK:-/tmp/opencode/archive-work}/test.$$"
CC="${CC:-cc}"
rm -rf "$WORK"
mkdir -p "$WORK/src/nested/deep" "$WORK/src/longpath" "$WORK/fx" "$WORK/expected"
trap 'rm -rf "$WORK"' EXIT

CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700
        -Wall -Wextra -Werror -Wno-sign-compare
        -I"$ROOT/include" -I"$ROOT/vendor/cJSON"
        -I"$ROOT/src/android/smali" -I"$ROOT/src/android/arsc"
        -I"$ROOT/src/formats/zip")
SAN=(-g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer)

python3 - "$WORK" <<'PY'
import gzip, io, os, random, struct, sys, tarfile, zlib, zipfile

W = sys.argv[1]
SRC = os.path.join(W, "src")
FX = os.path.join(W, "fx")
LONG = "l" * 110 + ".txt"


def put(rel, data):
    p = os.path.join(SRC, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(data)


put("alpha.txt", b"alpha\n")
put("empty", b"")
put(".hidden", b"hidden\n")
put("nested/beta.bin", bytes(range(256)) * 16)
put("nested/deep/gamma.txt", b"gamma\n")
put("longpath/" + LONG, b"long\n")
os.symlink("alpha.txt", os.path.join(SRC, "skip-link"))
with open(os.path.join(W, "plain.bin"), "wb") as f:
    f.write(random.Random(9).randbytes(8192))


def add(t, name, data=b"", typ=tarfile.REGTYPE, link="", mode=0o644):
    ti = tarfile.TarInfo(name)
    ti.size = len(data) if typ == tarfile.REGTYPE else 0
    ti.type = typ
    ti.linkname = link
    ti.mode = mode
    ti.mtime = 0
    t.addfile(ti, io.BytesIO(data) if typ == tarfile.REGTYPE else None)


with tarfile.open(os.path.join(FX, "basic.tar"), "w", format=tarfile.USTAR_FORMAT) as t:
    add(t, "alpha.txt", b"alpha\n")
    add(t, "sub/", typ=tarfile.DIRTYPE, mode=0o755)
    add(t, "sub/beta.txt", b"beta\n")
    add(t, "empty", b"")
    add(t, "link.txt", typ=tarfile.SYMTYPE, link="alpha.txt", mode=0o777)

with tarfile.open(os.path.join(FX, "pax.tar"), "w", format=tarfile.PAX_FORMAT) as t:
    add(t, "pax/" + "p" * 150 + ".txt", b"pax\n")
    add(t, "short.txt", b"short\n")

with tarfile.open(os.path.join(FX, "gnu.tar"), "w", format=tarfile.GNU_FORMAT) as t:
    add(t, "gnu/" + "g" * 150 + ".txt", b"gnu\n")

with tarfile.open(os.path.join(FX, "empty.tar"), "w"):
    pass

# Minimal manual ustar writer for hostile fixtures.
def octal(v, n):
    return (("%0*o" % (n - 1, v)).encode() + b"\0")[:n]


def hdr(name, data=b"", typ=b"0", link=b"", size=None):
    h = bytearray(512)
    h[:len(name)] = name[:100]
    h[100:108] = octal(0o644, 8)
    h[108:116] = octal(0, 8)
    h[116:124] = octal(0, 8)
    h[124:136] = octal(len(data) if size is None else size, 12)
    h[136:148] = octal(0, 12)
    h[148:156] = b"        "
    h[156:157] = typ
    h[157:157 + len(link)] = link[:100]
    h[257:263] = b"ustar\0"
    h[263:265] = b"00"
    h[329:337] = octal(0, 8)
    h[337:345] = octal(0, 8)
    h[148:156] = ("%06o\0 " % sum(h)).encode()
    return bytes(h)


def pad(d):
    return d + b"\0" * ((512 - len(d) % 512) % 512)


def paxrec(k, v):
    body = (" " + k + "=" + v + "\n").encode()
    n = len(body) + 1
    while len(str(n)) + len(body) != n:
        n += 1
    return str(n).encode() + body


# Global PAX "path" applies to the next member in this reader.
gd = paxrec("path", "renamed.txt")
open(os.path.join(FX, "gpax.tar"), "wb").write(
    hdr(b"pax_global_header", gd, b"g") + pad(gd) +
    hdr(b"orig.txt", b"gpax\n") + pad(b"gpax\n") + b"\0" * 1024)

# Hostile names plus symlink escapes.  Only good.txt may be extracted.
parts = []
for nm in (b"../escape.txt", b"/archive-evil-absolute.txt",
           b"a/../../archive-evil-escape2.txt", b"dir\\back.txt"):
    parts.append(hdr(nm, b"x") + pad(b"x"))
parts.append(hdr(b"badlink", b"", b"2", b"/etc/passwd"))
parts.append(hdr(b"rellink", b"", b"2", b"../outside"))
parts.append(hdr(b"good.txt", b"good\n") + pad(b"good\n"))
open(os.path.join(FX, "evil.tar"), "wb").write(b"".join(parts) + b"\0" * 1024)

# Symlinked parent: pivot -> safe, then pivot/file.txt must not be followed.
p = [hdr(b"pivot", b"", b"2", b"safe"), hdr(b"pivot/file.txt", b"through\n") + pad(b"through\n")]
open(os.path.join(FX, "pivot.tar"), "wb").write(b"".join(p) + b"\0" * 1024)

basic = open(os.path.join(FX, "basic.tar"), "rb").read()
open(os.path.join(FX, "trunc.tar"), "wb").write(basic[:600])
bad = bytearray(basic)
bad[10] ^= 0xFF
open(os.path.join(FX, "badsum.tar"), "wb").write(bad)

open(os.path.join(FX, "multi.gz"), "wb").write(
    gzip.compress(b"first\n") + gzip.compress(b"second\n") + gzip.compress(b""))
open(os.path.join(FX, "multi.expected"), "wb").write(b"first\nsecond\n")
good = gzip.compress(b"crc\n")
bc = bytearray(good)
bc[-8] ^= 0xFF
open(os.path.join(FX, "badcrc.gz"), "wb").write(bc)
bi = bytearray(good)
bi[-4] ^= 0x01
open(os.path.join(FX, "badisize.gz"), "wb").write(bi)
open(os.path.join(FX, "trunc.gz"), "wb").write(good[:-4])
open(os.path.join(FX, "reserved.gz"), "wb").write(b"\x1f\x8b\x08\x20" + b"\0" * 20)
open(os.path.join(FX, "empty.gz"), "wb").write(gzip.compress(b""))

data = b"flags\n"
co = zlib.compressobj(9, zlib.DEFLATED, -15)
defl = co.compress(data) + co.flush()
h = bytearray(b"\x1f\x8b\x08\x1e" + b"\0" * 4 + b"\x00\xff")
h += struct.pack("<H", 4) + b"ABCD" + b"name.txt\0" + b"a comment\0"
h += struct.pack("<H", zlib.crc32(bytes(h)) & 0xFFFF)
open(os.path.join(FX, "flags.gz"), "wb").write(
    bytes(h) + defl + struct.pack("<II", zlib.crc32(data), len(data)))
open(os.path.join(FX, "flags.expected"), "wb").write(data)

with zipfile.ZipFile(os.path.join(FX, "test.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("z.txt", b"zip\n")
    z.writestr("zd/", b"")
    z.writestr("../z-escape.txt", b"z")
    z.writestr("/archive-z-abs.txt", b"z")
    z.writestr("zq/../../archive-z2.txt", b"z")
PY

# Our sources must be warning-free on their own; the linked build relaxes one
# pre-existing ZIP warning and enables the sanitizers.
"$CC" "${CFLAGS[@]}" -fsyntax-only "$ROOT"/src/formats/archive/*.c \
    "$ROOT/src/tools/tool_archive.c"
"$CC" "${CFLAGS[@]}" "${SAN[@]}" -o "$WORK/test_archive" \
    "$ROOT/tests/test_archive.c" "$ROOT"/src/formats/archive/*.c \
    "$ROOT"/src/formats/zip/*.c
export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"
"$WORK/test_archive" "$WORK"

cat > "$WORK/driver.c" <<'EOF'
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char *execute_archive_list(cJSON *);
char *execute_archive_extract(cJSON *);
char *execute_archive_create(cJSON *);
char *execute_gzip_compress(cJSON *);
char *execute_gzip_decompress(cJSON *);
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    cJSON *args = cJSON_Parse(argv[2]);
    if (!args) return 3;
    char *r = strcmp(argv[1], "list") == 0 ? execute_archive_list(args) :
              strcmp(argv[1], "extract") == 0 ? execute_archive_extract(args) :
              strcmp(argv[1], "create") == 0 ? execute_archive_create(args) :
              strcmp(argv[1], "compress") == 0 ? execute_gzip_compress(args) :
              strcmp(argv[1], "decompress") == 0 ? execute_gzip_decompress(args) : NULL;
    cJSON_Delete(args);
    if (!r) return 4;
    puts(r);
    free(r);
    return 0;
}
EOF
"$CC" "${CFLAGS[@]}" "${SAN[@]}" -o "$WORK/archtool" "$WORK/driver.c" \
    "$ROOT/src/tools/tool_archive.c" "$ROOT"/src/formats/archive/*.c \
    "$ROOT"/src/formats/zip/*.c "$ROOT/vendor/cJSON/cJSON.c"

run_tool() { "$WORK/archtool" "$1" "$2" > "$WORK/tool_$3.json"; }
run_tool list "{\"path\":\"$WORK/created.tar\"}" list
run_tool extract "{\"path\":\"$WORK/created.tar\",\"out\":\"$WORK/toolout\"}" extract
run_tool create "{\"dir\":\"$WORK/src\",\"out\":\"$WORK/tool.tar.gz\",\"gzip\":1}" create
run_tool compress "{\"path\":\"$WORK/plain.bin\",\"out\":\"$WORK/tool.gz\"}" compress
run_tool decompress "{\"path\":\"$WORK/tool.gz\",\"out\":\"$WORK/tool.out\"}" decompress
run_tool list "{\"path\":\"$WORK/fx/evil.tar\"}" evil
run_tool extract "{\"path\":\"$WORK/fx/evil.tar\",\"out\":\"$WORK/toolevil\"}" evilextract
run_tool list "{\"path\":\"$WORK/fx/test.zip\"}" ziplist
run_tool extract "{\"path\":\"$WORK/fx/test.zip\",\"out\":\"$WORK/zipout\"}" zipextract
run_tool create "{\"dir\":\"$WORK/src\",\"out\":\"$WORK/src/inside.tar\"}" refuse
run_tool decompress "{\"path\":\"$WORK/fx/multi.gz\",\"out\":\"$WORK/capped.out\",\"max_out\":4}" capped

python3 - "$WORK" <<'PY'
import json, os, stat, sys, tarfile

W = sys.argv[1]
SRC = os.path.join(W, "src")
fails = []


def check(cond, msg):
    print(("  ok   - " if cond else "  FAIL - ") + msg)
    if not cond:
        fails.append(msg)


def load(name):
    with open(os.path.join(W, name)) as f:
        return json.load(f)


def body(path):
    with open(path, "rb") as f:
        return f.read()


def perms(path):
    return stat.S_IMODE(os.stat(path).st_mode)


with tarfile.open(os.path.join(W, "created.tar")) as t:
    members = {m.name.rstrip("/"): m for m in t.getmembers()}
    expected = {}
    for base, dirs, files in os.walk(SRC):
        for name in dirs + files:
            full = os.path.join(base, name)
            if os.path.islink(full):
                continue
            rel = os.path.relpath(full, SRC).replace(os.sep, "/")
            expected[rel] = full
    check(set(members) == set(expected), "created tar names match the source tree")
    check("skip-link" not in members, "tar_create skips symlinks")
    good = True
    for name, m in members.items():
        full = expected.get(name)
        if not full:
            continue
        if m.isdir():
            good = good and m.mode & 0o777 == 0o700
        elif m.isfile():
            good = good and m.mode & 0o777 == 0o600 and m.uid == 0 and m.gid == 0
            good = good and m.mtime == 0 and t.extractfile(m).read() == body(full)
    check(good, "created tar contents, modes, ownership and mtime")

with tarfile.open(os.path.join(W, "created.tar.gz")) as t:
    names = {m.name.rstrip("/") for m in t.getmembers()}
    check(names == set(expected), "created tar.gz opens with Python tarfile")
    check(all((t.extractfile(m).read() == body(expected[m.name.rstrip("/")]))
              for m in t.getmembers() if m.isfile()),
          "created tar.gz payloads match")

with tarfile.open(os.path.join(W, "tool.tar.gz")) as t:
    check({m.name.rstrip("/") for m in t.getmembers()} == set(expected),
          "archive_create tar.gz is valid")
leftovers = [n for n in os.listdir(W) if ".tmp" in n]
check(not leftovers, "no temporary files left behind")

l = load("tool_list.json")
check(l.get("status") == 0 and l.get("kind") == "tar" and l.get("count") >= 9,
      "tool archive_list")
e = load("tool_extract.json")
check(e.get("status") == 0 and e.get("files") >= 6 and e.get("unsafe") == 0,
      "tool archive_extract")
check(body(os.path.join(W, "toolout/alpha.txt")) == b"alpha\n", "tool extract payload")
check(load("tool_create.json").get("status") == 0, "tool archive_create")
check(load("tool_compress.json").get("status") == 0 and
      body(os.path.join(W, "tool.gz"))[:2] == b"\x1f\x8b", "tool gzip_compress")
check(load("tool_decompress.json").get("status") == 0 and
      body(os.path.join(W, "tool.out")) == body(os.path.join(W, "plain.bin")),
      "tool gzip_decompress")
evil = load("tool_evil.json")
check(evil.get("status") == 0 and evil.get("count") == 7, "tool lists hostile tar")
ev = load("tool_evilextract.json")
check(ev.get("status") == 0 and ev.get("unsafe") >= 6 and ev.get("files") == 1,
      "tool rejects hostile tar entries")
check(not os.path.exists(os.path.join(W, "escape.txt")), "tool extraction did not escape")
check(load("tool_refuse.json").get("status") == -1, "tool refuses output inside input")
check(load("tool_capped.json").get("status") == -1, "tool enforces max_out")
zl = load("tool_ziplist.json")
check(zl.get("status") == 0 and zl.get("kind") == "zip" and zl.get("count") == 5,
      "tool archive_list on zip")
ze = load("tool_zipextract.json")
check(ze.get("status") == 0 and ze.get("files") == 1 and ze.get("dirs") == 1 and
      ze.get("unsafe") >= 3, "tool archive_extract on zip")
check(body(os.path.join(W, "zipout/z.txt")) == b"zip\n", "zip extraction payload")
check(not os.path.lexists(os.path.join(W, "z-escape.txt")), "zip path did not escape")
check(not os.path.lexists(os.path.join(W, "archive-z2.txt")), "zip traversal did not escape")
check(not os.path.lexists("/archive-z-abs.txt"), "zip absolute path rejected")
check(os.path.exists(os.path.join(W, "toolevil/good.txt")), "tool extracted the safe member")
for bad in ("/archive-evil-absolute.txt", os.path.join(W, "archive-evil-escape2.txt"),
            os.path.join(W, "toolevil/dir\\back.txt"),
            os.path.join(W, "toolevil/badlink"),
            os.path.join(W, "toolevil/rellink")):
    check(not os.path.lexists(bad), "hostile path not created: " + bad)

for rel in ("alpha.txt", "empty", "nested/beta.bin", "nested/deep/gamma.txt",
            "longpath/" + "l" * 110 + ".txt"):
    check(body(os.path.join(W, "out1", rel)) == body(os.path.join(SRC, rel)),
          "extracted " + rel)
check(perms(os.path.join(W, "out1/alpha.txt")) == 0o600, "extracted file mode 0600")
check(perms(os.path.join(W, "out1/nested")) == 0o700, "extracted dir mode 0700")
sys.exit(1 if fails else 0)
PY

# Optional smoke test of the already-built CLI; never rebuild it here.  A
# binary produced before archive_* registration is a skip, not a failure.
if [ -x "$ROOT/agent-ej" ]; then
    CLI="$ROOT/agent-ej"
    out=$(cd "$ROOT" && timeout 60 "$CLI" tool archive_list \
          "path=$WORK/created.tar" 2>/dev/null) || out=${out:-}
    if printf '%s' "$out" | grep -q "Skill script not found"; then
        echo "SKIP - ./agent-ej predates archive_* registration"
    else
        printf '%s\n' "$out" > "$WORK/cli_list.json"
        python3 - "$WORK/cli_list.json" <<'PY'
import json, sys
o = json.load(open(sys.argv[1]))
assert o.get("status") == 0 and o.get("kind") == "tar" and o.get("count", 0) >= 9, o
print("ok   - CLI archive_list")
PY
        (cd "$ROOT" && timeout 60 "$CLI" tool archive_extract \
            "path=$WORK/created.tar" "out=$WORK/cliout" >/dev/null)
        cmp "$WORK/cliout/alpha.txt" "$WORK/src/alpha.txt"
        echo "ok   - CLI archive_extract"
    fi
fi
echo "PASS: archive tests"
