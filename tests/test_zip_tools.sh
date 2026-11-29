#!/usr/bin/env bash
# Native ZIP tool tests: build the five execute_zip_* functions with ASan+UBSan,
# then exercise create/list/info/test/extract, zip-slip rejection, duplicates,
# CRC/size corruption, zip bombs and a 12k-entry archive.
#
# Usage: tests/test_zip_tools.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${ZIPTOOL_WORK:-/tmp/opencode/ziptool-work}/test.$$"
CC="${CC:-cc}"
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

cat > "$WORK/driver.c" <<'EOF'
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char *execute_zip_list(cJSON *);
char *execute_zip_info(cJSON *);
char *execute_zip_extract(cJSON *);
char *execute_zip_create(cJSON *);
char *execute_zip_test(cJSON *);
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    cJSON *args = cJSON_Parse(argv[2]);
    if (!args) return 3;
    char *r = NULL;
    if (!strcmp(argv[1], "list")) r = execute_zip_list(args);
    else if (!strcmp(argv[1], "info")) r = execute_zip_info(args);
    else if (!strcmp(argv[1], "extract")) r = execute_zip_extract(args);
    else if (!strcmp(argv[1], "create")) r = execute_zip_create(args);
    else if (!strcmp(argv[1], "test")) r = execute_zip_test(args);
    if (!r) { cJSON_Delete(args); return 4; }
    puts(r);
    free(r);
    cJSON_Delete(args);
    return 0;
}
EOF

# Existing zip sources only; no project Makefile/binary is touched.
"$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 \
    -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -Wall -Wextra -I"$ROOT/include" -I"$ROOT/vendor/cJSON" \
    -I"$ROOT/vendor/linenoise" -I"$ROOT/src/formats/zip" \
    -I"$ROOT/src/android/smali" -I"$ROOT/src/android/arsc" \
    -o "$WORK/ziptool" "$WORK/driver.c" \
    "$ROOT/src/tools/tool_zip.c" "$ROOT/src/tools/tool_zip_util.c" \
    "$ROOT/src/tools/tool_zip_walk.c" \
    "$ROOT"/src/formats/zip/*.c "$ROOT/vendor/cJSON/cJSON.c"
export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"

DRIVER="$WORK/ziptool"
SRC="$WORK/src"
run() { "$DRIVER" "$1" "$2" > "$WORK/$3"; }

# Fixtures: hidden, nested, empty, a quote in a name, a symlink (must be skipped).
python3 - "$WORK" "$SRC" <<'PY'
import os, random, stat, sys, warnings, zipfile
W, SRC = sys.argv[1], sys.argv[2]
os.makedirs(os.path.join(SRC, "sub", "deep"))
def put(rel, data):
    p = os.path.join(SRC, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "wb").write(data)
put("hello.txt", b"Hello, World!\n")
put("sub/nested.bin", random.Random(7).randbytes(200000))
put("sub/deep/empty.bin", b"")
put(".hidden", b"hidden\n")
put('a"b.txt', b"quote\n")
os.symlink("/etc/passwd", os.path.join(SRC, "link_to_etc"))

# Zip-slip, absolute path, backslash, duplicate and symlink entries.
warnings.filterwarnings("ignore")
with zipfile.ZipFile(os.path.join(W, "evil.zip"), "w", zipfile.ZIP_STORED) as z:
    z.writestr("../escape.txt", "escape")
    z.writestr("/absolute.txt", "absolute")
    z.writestr("a/../../escape2.txt", "escape2")
    z.writestr("dir\\back.txt", "back")
    z.writestr("ok.txt", "ok")
    z.writestr("dup.txt", "one")
    z.writestr("dup.txt", "two")
    zi = zipfile.ZipInfo("link")
    zi.create_system = 3
    zi.external_attr = (stat.S_IFLNK | 0o777) << 16
    z.writestr(zi, "/etc/passwd")

with zipfile.ZipFile(os.path.join(W, "strip.zip"), "w", zipfile.ZIP_STORED) as z:
    z.writestr("top/a.txt", "a")
    z.writestr("top/b/c.txt", "c")
    z.writestr("top-only.txt", "only")

with zipfile.ZipFile(os.path.join(W, "many.zip"), "w", zipfile.ZIP_STORED) as z:
    for i in range(12000):
        z.writestr("dir%02d/file%05d.txt" % (i % 100, i), b"x")

open(os.path.join(W, "empty.zip"), "wb").close()
with zipfile.ZipFile(os.path.join(W, "empty_valid.zip"), "w"):
    pass
PY

run create "{\"dir\":\"$SRC\",\"out\":\"$WORK/a.zip\",\"compress\":1,\"align\":4}" create.json
run create "{\"dir\":\"$SRC\",\"out\":\"$WORK/a2.zip\",\"compress\":1,\"align\":4}" create2.json
run list "{\"path\":\"$WORK/a.zip\"}" list.json
run info "{\"path\":\"$WORK/a.zip\"}" info.json
run test "{\"path\":\"$WORK/a.zip\"}" test.json
run extract "{\"path\":\"$WORK/a.zip\",\"out\":\"$WORK/out\"}" extract.json
run extract "{\"path\":\"$WORK/a.zip\",\"out\":\"$WORK/out\"}" collision.json
run extract "{\"path\":\"$WORK/a.zip\",\"out\":\"$WORK/out\",\"overwrite\":1}" overwrite.json
run extract "{\"path\":\"$WORK/strip.zip\",\"out\":\"$WORK/stripout\",\"strip\":1}" strip.json
run extract "{\"path\":\"$WORK/strip.zip\",\"out\":\"$WORK/entryout\",\"entry\":\"top/a.txt\"}" entry.json
run info "{\"path\":\"$WORK/evil.zip\"}" evilinfo.json
run extract "{\"path\":\"$WORK/evil.zip\",\"out\":\"$WORK/evilout\"}" evilextract.json
run create "{\"dir\":\"$SRC\",\"out\":\"$SRC/inside.zip\"}" refuse.json
run list "{\"path\":\"$WORK/empty.zip\"}" empty.json
run list "{\"path\":\"$WORK/empty_valid.zip\"}" emptyvalid.json
run list "{\"path\":\"$WORK/many.zip\"}" many.json
run info "{\"path\":\"$WORK/many.zip\"}" manyinfo.json

# Corrupt one stored byte, and inflate one declared size past 1 GiB.
python3 - "$WORK" <<'PY'
import struct, sys, zipfile
W = sys.argv[1]
data = bytearray(open(W + "/a.zip", "rb").read())
with zipfile.ZipFile(W + "/a.zip") as z:
    zi = z.getinfo("hello.txt")
    n, m = struct.unpack_from("<HH", data, zi.header_offset + 26)
    data[zi.header_offset + 30 + n + m] ^= 0xff
open(W + "/corrupt.zip", "wb").write(data)

data = bytearray(open(W + "/a.zip", "rb").read())
big = 0x50000000
with zipfile.ZipFile(W + "/a.zip") as z:
    zi = z.getinfo("hello.txt")
    struct.pack_into("<I", data, zi.header_offset + 22, big)
eocd = data.rfind(b"PK\x05\x06")
p = struct.unpack_from("<I", data, eocd + 16)[0]
while data[p:p + 4] == b"PK\x01\x02":
    n, m, k = struct.unpack_from("<HHH", data, p + 28)
    if data[p + 46:p + 46 + n] == b"hello.txt":
        struct.pack_into("<I", data, p + 24, big)
        break
    p += 46 + n + m + k
open(W + "/bomb.zip", "wb").write(data)

# EOCD ZIP64 sentinel: info must report zip64.
data = bytearray(open(W + "/a.zip", "rb").read())
eocd = data.rfind(b"PK\x05\x06")
struct.pack_into("<I", data, eocd + 16, 0xffffffff)
open(W + "/zip64.zip", "wb").write(data)
PY

run test "{\"path\":\"$WORK/corrupt.zip\"}" corrupt.json
run test "{\"path\":\"$WORK/bomb.zip\"}" bomb.json
run extract "{\"path\":\"$WORK/bomb.zip\",\"out\":\"$WORK/bombout\"}" bombextract.json
run info "{\"path\":\"$WORK/zip64.zip\"}" zip64.json

if command -v zip > /dev/null 2>&1; then
    ( cd "$SRC" && zip -q -P secret "$WORK/encrypted.zip" hello.txt )
    run info "{\"path\":\"$WORK/encrypted.zip\"}" encinfo.json
    run test "{\"path\":\"$WORK/encrypted.zip\"}" enctest.json
    ENC=1
else
    ENC=0
fi

python3 - "$WORK" "$SRC" "$ENC" <<'PY'
import json, os, stat, struct, sys, zipfile
W, SRC, ENC = sys.argv[1], sys.argv[2], sys.argv[3] == "1"
fails = []
def check(cond, msg):
    print(("  ok   - " if cond else "  FAIL - ") + msg)
    if not cond: fails.append(msg)
def load(name):
    with open(os.path.join(W, name)) as f: return json.load(f)
def body(path):
    with open(path, "rb") as f: return f.read()
def perms(path):
    return stat.S_IMODE(os.stat(path).st_mode)

c = load("create.json")
check(c.get("rc") == 0 and c.get("files") == 5 and c.get("skipped") == 0,
      "create reports 5 regular files, symlink skipped")
check(body(W + "/a.zip") == body(W + "/a2.zip"), "create output is deterministic")
data = body(W + "/a.zip")
with zipfile.ZipFile(W + "/a.zip") as z:
    aligned = True
    for zi in z.infolist():
        n, m = struct.unpack_from("<HH", data, zi.header_offset + 26)
        aligned = aligned and (zi.header_offset + 30 + n + m) % 4 == 0
check(aligned, "align=4 offsets are 4-byte aligned")

l = load("list.json")
names = [e["name"] for e in l.get("entries", [])]
check(l.get("count") == 5 and len(names) == 5, "list returns all entries")
check(names == [".hidden", 'a"b.txt', "hello.txt", "sub/deep/empty.bin", "sub/nested.bin"],
      "list is sorted and cJSON escapes the quote")
check(all(len(e.get("crc32", "")) == 8 for e in l["entries"]), "crc32 is 8 hex digits")
check(all(e.get("method") in (0, 8) for e in l["entries"]), "methods are stored/deflate")
check(all(e.get("dir") is False for e in l["entries"]), "regular entries are not dirs")

i = load("info.json")
check(i.get("count") == 5 and i.get("unsafe_paths") == 0, "info counts entries and safe paths")
check(i.get("total_uncompressed") == 200027 and i.get("total_compressed") > 0,
      "info totals bytes")
check(0 <= i.get("ratio", -1) <= 1, "info ratio is sane")
check(i.get("eocd_offset", 0) > 0 and i.get("central_dir_size", 0) > 0,
      "info reports EOCD and central-directory size")
check(i.get("duplicates") == [] and i.get("zip64") is False and i.get("encrypted") == 0,
      "info has no duplicates/zip64/encryption for a plain zip")
check(i.get("comment") == "", "info comment is empty")

t = load("test.json")
check(t.get("rc") == 0 and t.get("ok") == 5 and t.get("bad_count") == 0,
      "test validates every CRC and size")

e = load("extract.json")
check(e.get("rc") == 0 and e.get("files") == 5 and e.get("skipped") == 0,
      "extract writes every safe entry")
check(e.get("bytes") == 200027, "extract reports decoded byte count")
check(body(os.path.join(W, "out/sub/nested.bin")) == body(os.path.join(SRC, "sub/nested.bin")),
      "extracted binary is byte-identical")
check(body(os.path.join(W, "out", 'a"b.txt')) == b"quote\n", "quoted filename extracted")
check(not os.path.exists(os.path.join(W, "out/link_to_etc")), "symlink entries are not created")
check(all(perms(os.path.join(W, "out", p)) == 0o600 for p in
          ["hello.txt", ".hidden", 'a"b.txt', "sub/nested.bin", "sub/deep/empty.bin"]),
      "files are mode 0600")
check(perms(os.path.join(W, "out/sub")) == 0o700 and perms(os.path.join(W, "out/sub/deep")) == 0o700,
      "created directories are mode 0700")

col = load("collision.json")
check(col.get("files") == 0 and col.get("skipped") == 5,
      "second extract skips collisions by default")
ow = load("overwrite.json")
check(ow.get("files") == 5 and ow.get("skipped") == 0, "overwrite=1 replaces files")

st = load("strip.json")
check(st.get("files") == 2 and os.path.exists(W + "/stripout/a.txt") and
      os.path.exists(W + "/stripout/b/c.txt") and not os.path.exists(W + "/stripout/top-only.txt"),
      "strip=1 removes leading components")
en = load("entry.json")
check(en.get("files") == 1 and os.path.exists(W + "/entryout/top/a.txt") and
      not os.path.exists(W + "/entryout/top/b"), "entry= extracts exactly one entry")

ei = load("evilinfo.json")
check("dup.txt" in ei.get("duplicates", []), "info reports duplicate names")
check(ei.get("unsafe_paths", 0) >= 4, "info counts absolute/backslash/.. paths")
ee = load("evilextract.json")
check(ee.get("files") == 2 and ee.get("skipped") == 6 and ee.get("unsafe", 0) >= 4,
      "extract rejects zip-slip, symlink and duplicate entries")
check(body(os.path.join(W, "evilout/dup.txt")) == b"one", "first duplicate wins by default")
for bad in ["../escape.txt", "/absolute.txt", "../../escape2.txt"]:
    check(not os.path.exists(os.path.join(W, bad)), "no path escape via " + bad)
check(not os.path.exists(os.path.join(W, "evilout/link")), "symlink entry rejected")
check(os.path.exists(os.path.join(W, "evilout/ok.txt")), "safe entry still extracted")

r = load("refuse.json")
check("error" in r and not os.path.exists(os.path.join(SRC, "inside.zip")),
      "create refuses an output inside the input directory")
check("error" in load("empty.json") and "error" in load("emptyvalid.json"),
      "list rejects empty files and empty archives")

m = load("many.json")
check(m.get("count") == 12000 and len(m.get("entries", [])) == 12000,
      "list handles 12k entries")
mi = load("manyinfo.json")
check(mi.get("count") == 12000, "info handles 12k entries")

co = load("corrupt.json")
check(co.get("rc") == 1 and co.get("bad_count") == 1 and
      co["bad"][0]["name"] == "hello.txt", "test detects a corrupted entry")
bo = load("bomb.json")
check(bo.get("rc") == 1 and any("1 GiB" in b["reason"] for b in bo.get("bad", [])),
      "test refuses uncompressed sizes over 1 GiB")
be = load("bombextract.json")
check(be.get("skipped") == 1 and not os.path.exists(W + "/bombout/hello.txt"),
      "extract skips an over-1-GiB entry")
check(load("zip64.json").get("zip64") is True, "info reports the ZIP64 sentinel")

if ENC:
    check(load("encinfo.json").get("encrypted", 0) >= 1, "info counts encrypted entries")
    et = load("enctest.json")
    check(et.get("rc") == 1 and any("encrypted" in b["reason"] for b in et.get("bad", [])),
          "test reports encrypted entries as bad")
else:
    print("  skip - zip CLI not installed; encrypted-entry check skipped")

if fails:
    print("FAILED: %d assertion(s)" % len(fails))
    sys.exit(1)
print("PASS: all ZIP tool assertions")
PY
