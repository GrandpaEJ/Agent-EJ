#!/usr/bin/env bash
# Build and run the native ELF tool wrappers (plain + ASan/UBSan).
# Covers plain paths, a deflated ELF entry inside a ZIP, filters and failures.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CC="${CC:-cc}"
WORK="${TMPDIR:-/tmp}/opencode/elftool-work/run-$$"
rm -rf "$WORK"
mkdir -p "$WORK" || { echo "FAIL - cannot create $WORK"; exit 1; }
trap 'rm -rf "$WORK"' EXIT

CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L
        -I"$ROOT/include" -I"$ROOT/src/android/smali"
        -I"$ROOT/vendor/cJSON" -I"$ROOT/vendor/linenoise"
        -Wall -Wextra -Werror -g)
# format_zip.c predates this tool and has one sign-compare warning.
BUILD_FLAGS=("${CFLAGS[@]}" -Wno-sign-compare)
SRC=("$ROOT/tests/test_elf_tools.c"
     "$ROOT/src/tools/tool_elf.c" "$ROOT/src/tools/tool_elf_util.c"
     "$ROOT/src/formats/elf/format_elf.c" "$ROOT/src/formats/elf/format_elf_sec.c"
     "$ROOT/src/formats/elf/format_elf_sym.c" "$ROOT/src/formats/elf/format_elf_report.c"
     "$ROOT/src/core/mmap_file.c" "$ROOT/src/formats/zip/"*.c
     "$ROOT/vendor/cJSON/cJSON.c")

ZIP="$WORK/elfs.zip"
python3 - "$ZIP" /bin/ls <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.write(sys.argv[2], "bin/ls", compress_type=zipfile.ZIP_DEFLATED)
    z.write(sys.argv[2], "bin/ls-stored", compress_type=zipfile.ZIP_STORED)
    z.writestr("bad.txt", b"this is not an ELF file\n")
PY

validate() {
    python3 - "$1" <<'PY'
import json, sys

lines = open(sys.argv[1], encoding="utf-8").read().splitlines()
cases, cur, buf = {}, None, []
for line in lines:
    if line.startswith("CASE "):
        if cur:
            cases[cur] = "\n".join(buf)
        cur, buf = line[5:].strip(), []
    else:
        buf.append(line)
if cur:
    cases[cur] = "\n".join(buf)

def get(name):
    assert name in cases, "missing case " + name
    assert cases[name].strip(), "empty case " + name
    return json.loads(cases[name])

info = get("info_plain")
assert info["status"] == 0
assert info["class"] == 64
assert info["endian"] in ("little", "big")
assert isinstance(info["entry_addr"], str) and info["entry_addr"].startswith("0x")
assert info["sections"] > 0 and info["segments"] > 0 and info["symbols"] > 0
assert "ELF64" in info["report"]
assert isinstance(info["needed"], list)
assert isinstance(info["section_list"], list) and info["section_list"]
for sec in info["section_list"]:
    for key in ("idx", "name", "type", "addr", "offset", "size", "flags"):
        assert key in sec, "section key " + key
    assert all(ord(c) >= 0x20 for c in sec["name"]), "unsanitised section name"

syms = get("symbols_plain")
assert syms["status"] == 0
assert syms["count"] == 10 and syms["total"] >= 10
assert len(syms["symbols"]) == 10
for line in syms["symbols"]:
    parts = line.split("\t")
    assert len(parts) == 5, line
    assert parts[2].startswith("0x")
    assert int(parts[3]) >= 0

flt = get("symbols_filter")
assert flt["status"] == 0 and 0 < flt["count"] <= 5
assert all(s.startswith("GLOBAL\tFUNC\t") for s in flt["symbols"])

named = get("symbols_name")
assert named["status"] == 0 and named["count"] > 0
assert all("getenv" in s.split("\t")[4] for s in named["symbols"])
for badname in ("symbols_bad_bind", "symbols_bad_type"):
    assert get(badname)["status"] == 1

needed = get("needed_plain")
assert needed["status"] == 0
assert isinstance(needed["soname"], str)
assert needed["count"] == len(needed["needed"])

strings = get("strings_plain")
assert strings["status"] == 0 and 0 < strings["count"] <= 100
assert len(strings["strings"]) == strings["count"]
seen, last = set(), -1
for ent in strings["strings"]:
    off = int(ent["offset"], 16)
    assert off > last, "offsets not in file order"
    last = off
    assert len(ent["text"]) >= 8 and ent["text"].strip()
    assert ent["text"] not in seen, "duplicate string"
    seen.add(ent["text"])

sf = get("strings_filter")
assert sf["status"] == 0
assert all("libc" in ent["text"] for ent in sf["strings"])

off = get("strings_offset")
assert off["status"] == 0 and off["count"] <= 20
assert all(int(ent["offset"], 16) >= 0x1000 for ent in off["strings"])
assert all(len(ent["text"]) >= 16 for ent in off["strings"])

if "info_apk" in cases:
    ap = get("info_apk")
    assert ap["status"] == 0 and ap["class"] == 64 and ap["symbols"] > 0
    assert ap["entry"] == "bin/ls" and ap["path"].endswith("elfs.zip")
    s = get("symbols_apk")
    assert s["status"] == 0 and s["count"] == 20 and s["total"] >= 20
    st = get("strings_apk")
    assert st["status"] == 0 and st["count"] > 0
    stored = get("info_apk_stored")
    assert stored["status"] == 0 and stored["class"] == 64 and stored["symbols"] > 0
    assert get("strings_apk_stored")["count"] > 0

raw = get("strings_apk_invalid")
assert raw["status"] == 0 and raw["count"] > 0  # raw byte scan needs no ELF header

for name in ("info_missing", "info_apk_missing", "info_apk_invalid"):
    if name in cases:
        err = get(name)
        assert err["status"] == 1 and isinstance(err["error"], str) and err["error"]

print("json ok")
PY
}

FAIL=0
build_run() { # label, extra flags...
    local label="$1"; shift
    local bin="$WORK/test_elf_tools_$label"
    if ! "$CC" "${BUILD_FLAGS[@]}" "$@" -o "$bin" "${SRC[@]}"; then
        echo "FAIL - $label build"
        return 1
    fi
    if ! "$bin" "$ZIP" /bin/ls "$WORK/no-such-file" > "$WORK/$label.json"; then
        echo "FAIL - $label run"
        return 1
    fi
    if ! validate "$WORK/$label.json"; then
        echo "FAIL - $label JSON"
        return 1
    fi
    echo "PASS - $label"
}

echo "== tool warning check"
if ! "$CC" "${CFLAGS[@]}" -fsyntax-only \
        "$ROOT/src/tools/tool_elf.c" "$ROOT/src/tools/tool_elf_util.c"; then
    echo "FAIL - tool sources are not warning-free"
    FAIL=1
fi

echo "== plain build"
build_run plain -O2 || FAIL=1
echo "== asan/ubsan build"
if "$CC" "${BUILD_FLAGS[@]}" -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
        -o "$WORK/probe" "${SRC[@]}" >/dev/null 2>&1; then
    rm -f "$WORK/probe"
    if ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
       UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
       build_run sanitizer -O1 -fno-omit-frame-pointer -fsanitize=address,undefined; then
        :
    else
        FAIL=1
    fi
else
    echo "SKIP - sanitizer build not supported by $CC"
fi

echo "== line limits"
for f in src/tools/tool_elf.c src/tools/tool_elf_util.c tests/test_elf_tools.c; do
    n=$(wc -l < "$ROOT/$f")
    echo "LOC $f: $n"
    if [ "$n" -gt 250 ]; then
        echo "FAIL - $f exceeds 250 lines"
        FAIL=1
    fi
done

if [ "$FAIL" -eq 0 ]; then
    echo "ok: all ELF tool tests passed"
else
    echo "FAIL: ELF tool tests"
fi
exit "$FAIL"
