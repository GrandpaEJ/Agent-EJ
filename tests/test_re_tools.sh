#!/usr/bin/env bash
# End-to-end regression gate for the reverse-engineering tool expansion.
#
# Exercises every CLI tool added by the RE batch (elf_*, sysinfo, zip_*,
# dex_*, verify_apk/zipalign) against real fixtures, including failure paths.
# JSON is always parsed with python3; no output formatting is grepped.
#
# Exit 0 on success, 77 when ./agent-ej is missing, 1 on any failed check.
# Temp files live under /tmp/opencode/re-tools.XXXX and are removed on exit.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
AGENT_EJ="${AGENT_EJ:-$ROOT/agent-ej}"
case $AGENT_EJ in
    /*) ;;
    *) AGENT_EJ="$ROOT/$AGENT_EJ" ;;
esac

if [ ! -x "$AGENT_EJ" ]; then
    printf 'skip: %s not built (run make first)\n' "$AGENT_EJ"
    exit 77
fi

if ! command -v python3 >/dev/null 2>&1; then
    printf 'not ok 1 - python3 is required\n'
    printf '# summary: 1 checks, 0 passed, 1 failed, 0 skipped\n'
    exit 1
fi
if ! command -v timeout >/dev/null 2>&1; then
    printf 'not ok 1 - timeout(1) is required\n'
    printf '# summary: 1 checks, 0 passed, 1 failed, 0 skipped\n'
    exit 1
fi

mkdir -p /tmp/opencode || exit 1
WORK="$(mktemp -d /tmp/opencode/re-tools.XXXXXX)" || {
    printf 'not ok 1 - mktemp failed\n'
    exit 1
}
trap 'rm -rf "$WORK"' EXIT
trap 'exit 130' INT TERM HUP
cd "$WORK" || exit 1

CHECK="$WORK/re_tools_check.py"
cat > "$CHECK" <<'PYCHECK'
#!/usr/bin/env python3
"""Assertions for tests/test_re_tools.sh: parse JSON and check shape/values."""
import hashlib
import json
import os
import re
import sys


def die(msg):
    print("assertion failed: %s" % msg)
    sys.exit(1)


def load(path):
    try:
        with open(path, "r", encoding="utf-8") as fh:
            return json.load(fh)
    except Exception as exc:
        die("cannot parse JSON in %s: %s" % (path, exc))


def obj(v, what):
    if not isinstance(v, dict):
        die("%s is not a JSON object (%r)" % (what, v))
    return v


def arr(v, what):
    if not isinstance(v, list):
        die("%s is not a JSON array (%r)" % (what, v))
    return v


def s(v, what, nonempty=True):
    if not isinstance(v, str):
        die("%s is not a string (%r)" % (what, v))
    if nonempty and not v:
        die("%s is empty" % what)
    return v


def i(v, what, lo=None, hi=None):
    if not isinstance(v, int) or isinstance(v, bool):
        die("%s is not an integer (%r)" % (what, v))
    if lo is not None and v < lo:
        die("%s=%d is below %d" % (what, v, lo))
    if hi is not None and v > hi:
        die("%s=%d is above %d" % (what, v, hi))
    return v


def num(v, what):
    if not isinstance(v, (int, float)) or isinstance(v, bool):
        die("%s is not numeric (%r)" % (what, v))
    return v


def eq(got, want, what):
    if got != want:
        die("%s is %r, want %r" % (what, got, want))


def status_zero(d, what):
    eq(i(d.get("status"), what + ".status"), 0, what + ".status")


def counts(d, what):
    d = obj(d, what)
    for key in ("added", "removed", "changed"):
        if key in d and d[key] is not None:
            i(d[key], "%s.%s" % (what, key), 0)
    for key in ("added_examples", "removed_examples", "changed_examples"):
        if key in d:
            arr(d[key], "%s.%s" % (what, key))
    return d


mode = sys.argv[1]
a = sys.argv[2:]

if mode == "schema":
    data = arr(load(a[0]), "tools output")
    required = (
        "elf_info", "elf_symbols", "elf_needed", "elf_strings",
        "sysinfo",
        "zip_list", "zip_info", "zip_extract", "zip_create", "zip_test",
        "dex_stats", "dex_refs", "dex_diff",
        "verify_apk", "zipalign",
    )
    names = []
    for idx, ent in enumerate(data):
        ent = obj(ent, "schema[%d]" % idx)
        fn = obj(ent.get("function"), "schema[%d].function" % idx)
        name = s(fn.get("name"), "schema[%d].function.name" % idx)
        obj(fn.get("parameters"), "schema[%d].parameters" % idx)
        names.append(name)
    for name in required:
        n = names.count(name)
        if n != 1:
            die("%s appears %d times in the schema, want exactly 1" % (name, n))
    if "apk_verify" in names:
        die("apk_verify is an execution alias and must not add a second "
            "schema entry")
    print("schema: %d entries, %d required new names" % (len(data), len(required)))

elif mode == "sysinfo":
    d = obj(load(a[0]), "sysinfo")
    status_zero(d, "sysinfo")
    i(d.get("mem_total_kb"), "mem_total_kb", 1)
    i(d.get("mem_free_kb"), "mem_free_kb", 0)
    i(d.get("ncpu"), "ncpu", 1)
    i(d.get("uptime_s"), "uptime_s", 0)
    cpu = obj(d.get("cpu"), "cpu")
    i(cpu.get("pct"), "cpu.pct", 0, 100)
    i(cpu.get("user_ms"), "cpu.user_ms", 0)
    i(cpu.get("idle_ms"), "cpu.idle_ms", 0)

elif mode == "sysinfo-cores":
    base = obj(load(a[0]), "sysinfo base")
    d = obj(load(a[1]), "sysinfo cores")
    status_zero(d, "sysinfo cores")
    ncpu = i(base.get("ncpu"), "base.ncpu", 1)
    eq(i(d.get("ncpu"), "cores.ncpu", 1), ncpu, "cores.ncpu")
    cores = arr(d.get("cores"), "cores")
    eq(len(cores), ncpu, "len(cores)")
    for idx, v in enumerate(cores):
        i(v, "cores[%d]" % idx, 0, 100)

elif mode == "elf-info":
    d = obj(load(a[0]), "elf_info")
    status_zero(d, "elf_info")
    want_class = int(a[1])
    cls = i(d.get("class"), "elf_info.class")
    if cls not in (32, 64):
        die("ELF class %d is not 32 or 64" % cls)
    eq(cls, want_class, "elf_info.class (host word size)")
    sections = i(d.get("sections"), "elf_info.sections", 1)
    i(d.get("segments"), "elf_info.segments", 1)
    i(d.get("symbols"), "elf_info.symbols", 0)
    s(d.get("type"), "elf_info.type")
    s(d.get("machine"), "elf_info.machine")
    s(d.get("entry_addr"), "elf_info.entry_addr")
    s(d.get("report"), "elf_info.report")
    needed = arr(d.get("needed"), "elf_info.needed")
    for idx, lib in enumerate(needed):
        s(lib, "needed[%d]" % idx)
    sl = arr(d.get("section_list"), "elf_info.section_list")
    eq(len(sl), min(sections, 512), "len(section_list)")
    if not sl:
        die("section_list is empty")
    for idx, sec in enumerate(sl):
        sec = obj(sec, "section[%d]" % idx)
        s(sec.get("name"), "section[%d].name" % idx, nonempty=False)
        i(sec.get("idx"), "section[%d].idx" % idx, 0)
        i(sec.get("size"), "section[%d].size" % idx, 0)

elif mode == "elf-info-zip":
    d = obj(load(a[0]), "elf_info apk")
    status_zero(d, "elf_info apk")
    eq(s(d.get("path"), "elf_info apk.path"), a[1], "elf_info apk.path")
    eq(s(d.get("entry"), "elf_info apk.entry"), a[2], "elf_info apk.entry")
    eq(i(d.get("class"), "elf_info apk.class"), int(a[3]), "elf_info apk.class")
    i(d.get("sections"), "elf_info apk.sections", 1)
    arr(d.get("needed"), "elf_info apk.needed")

elif mode == "elf-symbols":
    d = obj(load(a[0]), "elf_symbols")
    status_zero(d, "elf_symbols")
    count = i(d.get("count"), "elf_symbols.count", 0, 5)
    total = i(d.get("total"), "elf_symbols.total", 1)
    if count > total:
        die("count %d exceeds total %d" % (count, total))
    if count == 0:
        die("elf_symbols returned no rows for a limit of 5")
    syms = arr(d.get("symbols"), "elf_symbols.symbols")
    eq(len(syms), count, "len(symbols)")
    for idx, row in enumerate(syms):
        row = s(row, "symbols[%d]" % idx)
        parts = row.split("\t")
        if len(parts) != 5:
            die("symbols[%d] has %d tab fields, want 5: %r"
                % (idx, len(parts), row))
        if parts[0] not in ("LOCAL", "GLOBAL", "WEAK", "UNIQUE", "OTHER"):
            die("symbols[%d] has bad binding %r" % (idx, parts[0]))
        if parts[1] not in ("NOTYPE", "OBJECT", "FUNC", "SECTION", "FILE",
                            "COMMON", "TLS", "IFUNC", "OTHER"):
            die("symbols[%d] has bad type %r" % (idx, parts[1]))
        if not parts[2].startswith("0x"):
            die("symbols[%d] value is not hex: %r" % (idx, parts[2]))
        if not parts[3].isdigit():
            die("symbols[%d] size is not decimal: %r" % (idx, parts[3]))

elif mode == "elf-needed":
    d = obj(load(a[0]), "elf_needed")
    status_zero(d, "elf_needed")
    s(d.get("soname"), "elf_needed.soname", nonempty=False)
    needed = arr(d.get("needed"), "elf_needed.needed")
    eq(i(d.get("count"), "elf_needed.count", 1), len(needed), "needed count")
    for idx, lib in enumerate(needed):
        s(lib, "needed[%d]" % idx)

elif mode == "elf-error":
    d = obj(load(a[0]), "elf error")
    eq(i(d.get("status"), "elf error status"), 1, "elf error status")
    s(d.get("error"), "elf error message")

elif mode == "elf-strings":
    d = obj(load(a[0]), "elf_strings")
    status_zero(d, "elf_strings")
    minimum = int(a[1])
    limit = int(a[2])
    count = i(d.get("count"), "elf_strings.count", 1, limit)
    rows = arr(d.get("strings"), "elf_strings.strings")
    eq(len(rows), count, "len(strings)")
    eq(count, limit, "strings count (fixture has more than the limit)")
    seen = set()
    offsets = set()
    for idx, row in enumerate(rows):
        row = obj(row, "strings[%d]" % idx)
        text = s(row.get("text"), "strings[%d].text" % idx)
        off = s(row.get("offset"), "strings[%d].offset" % idx)
        if len(text) < minimum:
            die("strings[%d] shorter than min=%d: %r"
                % (idx, minimum, text))
        if text in seen:
            die("duplicate string %r" % text)
        seen.add(text)
        if not re.fullmatch(r"0x[0-9a-f]+", off):
            die("strings[%d].offset is not hex: %r" % (idx, off))
        value = int(off, 16)
        if value in offsets:
            die("duplicate string offset %r" % off)
        offsets.add(value)

elif mode == "zip-create":
    d = obj(load(a[0]), "zip_create")
    eq(i(d.get("rc"), "zip_create.rc"), 0, "zip_create.rc")
    eq(s(d.get("out"), "zip_create.out"), a[1], "zip_create.out")
    eq(i(d.get("files"), "zip_create.files"), int(a[2]), "zip_create.files")
    eq(i(d.get("skipped"), "zip_create.skipped"), 0, "zip_create.skipped")
    i(d.get("bytes"), "zip_create.bytes", 1)
    i(d.get("compress"), "zip_create.compress", 0, 1)
    i(d.get("align"), "zip_create.align", 0, 4096)

elif mode == "zip-list":
    d = obj(load(a[0]), "zip_list")
    count = i(d.get("count"), "zip_list.count", 1)
    eq(count, int(a[1]), "zip_list.count")
    entries = arr(d.get("entries"), "zip_list.entries")
    eq(len(entries), count, "len(entries)")
    names = set()
    for idx, ent in enumerate(entries):
        ent = obj(ent, "entries[%d]" % idx)
        name = s(ent.get("name"), "entries[%d].name" % idx)
        names.add(name)
        i(ent.get("size"), "entries[%d].size" % idx, 0)
        i(ent.get("compressed"), "entries[%d].compressed" % idx, 0)
        if i(ent.get("method"), "entries[%d].method" % idx) not in (0, 8):
            die("entries[%d] has unsupported method" % idx)
        if not re.fullmatch(r"[0-9a-f]{8}", s(ent.get("crc32"),
                                               "entries[%d].crc32" % idx)):
            die("entries[%d].crc32 is not 8 hex digits" % idx)
        if not isinstance(ent.get("dir"), bool):
            die("entries[%d].dir is not a boolean" % idx)
    want = {".dotfile", ".hidden/c.txt", "a.txt", "sub/b.txt"}
    eq(names, want, "zip entry names")

elif mode == "zip-info":
    d = obj(load(a[0]), "zip_info")
    count = i(d.get("count"), "zip_info.count", 1)
    eq(count, int(a[1]), "zip_info.count")
    i(d.get("total_uncompressed"), "total_uncompressed", 1)
    i(d.get("total_compressed"), "total_compressed", 1)
    num(d.get("ratio"), "ratio")
    i(d.get("eocd_offset"), "eocd_offset", 0)
    i(d.get("central_dir_offset"), "central_dir_offset", 0)
    i(d.get("central_dir_size"), "central_dir_size", 0)
    eq(arr(d.get("duplicates"), "duplicates"), [], "duplicates")
    eq(d.get("zip64"), False, "zip64")
    eq(i(d.get("encrypted"), "encrypted", 0), 0, "encrypted")
    unsafe = i(d.get("unsafe_paths"), "unsafe_paths", 0)
    if int(a[2]) == 0:
        eq(unsafe, 0, "unsafe_paths (clean archive)")
    elif unsafe < int(a[2]):
        die("unsafe_paths=%d is below %s" % (unsafe, a[2]))
    eq(i(d.get("dirs"), "dirs", 0), 0, "dirs")
    eq(i(d.get("rc"), "zip_info.rc"), 0, "zip_info.rc")

elif mode == "zip-test-ok":
    d = obj(load(a[0]), "zip_test")
    eq(i(d.get("rc"), "zip_test.rc"), 0, "zip_test.rc")
    count = i(d.get("count"), "zip_test.count", 1)
    eq(count, int(a[1]), "zip_test.count")
    eq(i(d.get("ok"), "zip_test.ok"), count, "zip_test.ok")
    eq(i(d.get("bad_count"), "zip_test.bad_count"), 0, "zip_test.bad_count")
    eq(arr(d.get("bad"), "zip_test.bad"), [], "zip_test.bad")

elif mode == "zip-test-bad":
    d = obj(load(a[0]), "zip_test corrupt")
    rc = i(d.get("rc"), "corrupt.rc", 0)
    if rc == 0:
        die("zip_test on a corrupt entry reported rc=0")
    badn = i(d.get("bad_count"), "corrupt.bad_count", 1)
    bad = arr(d.get("bad"), "corrupt.bad")
    eq(len(bad), badn, "len(corrupt.bad)")
    total = i(d.get("count"), "corrupt.count", 1)
    i(d.get("ok"), "corrupt.ok", 0)
    eq(i(d.get("ok"), "corrupt.ok") + badn, total, "ok + bad_count")
    for idx, ent in enumerate(bad):
        ent = obj(ent, "bad[%d]" % idx)
        s(ent.get("name"), "bad[%d].name" % idx)
        s(ent.get("reason"), "bad[%d].reason" % idx)

elif mode == "zip-extract":
    d = obj(load(a[0]), "zip_extract")
    eq(i(d.get("rc"), "zip_extract.rc"), 0, "zip_extract.rc")
    eq(i(d.get("files"), "zip_extract.files"), int(a[1]), "zip_extract.files")
    eq(i(d.get("skipped"), "zip_extract.skipped"), 0, "zip_extract.skipped")
    eq(i(d.get("unsafe"), "zip_extract.unsafe"), 0, "zip_extract.unsafe")
    i(d.get("bytes"), "zip_extract.bytes", 1)

elif mode == "zip-extract-unsafe":
    d = obj(load(a[0]), "zip_extract unsafe")
    eq(i(d.get("rc"), "unsafe.rc"), 0, "unsafe.rc")
    eq(i(d.get("files"), "unsafe.files"), 1, "unsafe.files")
    i(d.get("unsafe"), "unsafe.unsafe", 1)
    i(d.get("skipped"), "unsafe.skipped", 1)
    outdir, sandbox = a[1], a[2]
    if not os.path.isdir(outdir):
        die("zip_extract did not create %s" % outdir)
    rels = []
    for root, dirs, files in os.walk(outdir):
        for name in files:
            rels.append(os.path.relpath(os.path.join(root, name), outdir))
    eq(sorted(rels), ["ok.txt"], "files written by unsafe archive")
    with open(os.path.join(outdir, "ok.txt"), "rb") as fh:
        eq(fh.read(), b"ok\n", "ok.txt contents")
    for name in os.listdir(sandbox):
        if name != os.path.basename(outdir.rstrip("/")):
            die("zip-slip wrote %r outside the output directory" % name)
    if os.path.exists(os.path.join(sandbox, "escape.txt")):
        die("zip-slip wrote ../escape.txt outside the output directory")

elif mode == "zip-error":
    d = obj(load(a[0]), "zip error")
    s(d.get("error"), "zip error message")
    if "rc" in d and d["rc"] is not None:
        i(d["rc"], "zip error rc")

elif mode == "zipalign":
    d = obj(load(a[0]), "zipalign")
    eq(s(d.get("status"), "zipalign.status"), "success", "zipalign.status")
    eq(s(d.get("output"), "zipalign.output"), a[1], "zipalign.output")
    if not os.path.isfile(a[1]) or os.path.getsize(a[1]) == 0:
        die("zipalign output %s is missing or empty" % a[1])

elif mode == "smali-assemble":
    d = obj(load(a[0]), "smali_assemble")
    status_zero(d, "smali_assemble")
    eq(s(d.get("output"), "smali_assemble.output"), a[1], "output")
    eq(i(d.get("dex_count"), "smali_assemble.dex_count"), 1, "dex_count")
    try:
        with open(a[1], "rb") as fh:
            head = fh.read(8)
    except OSError as exc:
        die("cannot read assembled DEX: %s" % exc)
    if len(head) < 8 or head[:4] != b"dex\n" or head[7] != 0:
        die("assembled file has no DEX magic: %r" % head)
    if not head[4:7].isdigit():
        die("assembled DEX version is not decimal: %r" % head[4:7])

elif mode == "dex-stats":
    d = obj(load(a[0]), "dex_stats")
    eq(i(d.get("classes"), "dex_stats.classes"), 2, "dex_stats.classes")
    i(d.get("methods"), "dex_stats.methods", 1)
    i(d.get("fields"), "dex_stats.fields", 1)
    i(d.get("strings"), "dex_stats.strings", 1)
    i(d.get("types"), "dex_stats.types", 1)
    i(d.get("protos"), "dex_stats.protos", 1)
    i(d.get("code_items"), "dex_stats.code_items", 1)
    i(d.get("instructions"), "dex_stats.instructions", 1)
    i(d.get("try_blocks"), "dex_stats.try_blocks", 1)
    i(d.get("catch_handlers"), "dex_stats.catch_handlers", 1)
    s(d.get("largest_class"), "dex_stats.largest_class")

elif mode == "dex-refs-find":
    d = obj(load(a[0]), "dex_refs find")
    query = s(d.get("query"), "dex_refs.query")
    eq(query, a[1], "dex_refs.query")
    methods = arr(d.get("methods"), "dex_refs.methods")
    if not methods:
        die("dex_refs find returned no methods")
    found = False
    for idx, m in enumerate(methods):
        m = s(m, "methods[%d]" % idx)
        if a[1] not in m:
            die("methods[%d]=%r does not contain the query" % (idx, m))
        if m == a[2]:
            found = True
    if not found:
        die("exact method %r is missing from the find result" % a[2])

elif mode == "dex-refs-callees":
    d = obj(load(a[0]), "dex_refs callees")
    eq(s(d.get("class"), "dex_refs.class"), a[1], "dex_refs.class")
    methods = arr(d.get("methods"), "dex_refs.methods")
    if not methods:
        die("dex_refs callees returned no methods")
    found = False
    for idx, ent in enumerate(methods):
        ent = obj(ent, "methods[%d]" % idx)
        name = s(ent.get("method"), "methods[%d].method" % idx)
        callees = arr(ent.get("callees"), "methods[%d].callees" % idx)
        for j, callee in enumerate(callees):
            s(callee, "methods[%d].callees[%d]" % (idx, j))
        if name == a[2] and a[3] in callees:
            found = True
    if not found:
        die("%r does not call %r in the callees result" % (a[2], a[3]))

elif mode == "dex-refs-callers":
    d = obj(load(a[0]), "dex_refs callers")
    eq(s(d.get("method"), "dex_refs.method"), a[1], "dex_refs.method")
    i(d.get("count"), "dex_refs.count", 1)
    callers = arr(d.get("callers"), "dex_refs.callers")
    if a[2] not in callers:
        die("expected caller %r in %r" % (a[2], callers))
    if len(callers) > 100:
        die("dex_refs callers ignored its default limit")

elif mode == "dex-diff-zero":
    d = obj(load(a[0]), "dex_diff identical")
    for group in ("classes", "methods", "fields"):
        g = counts(d.get(group), "dex_diff.%s" % group)
        for key in ("added", "removed", "changed"):
            if key in g and g[key] is not None and g[key] != 0:
                die("identical DEX reports %s.%s=%d" % (group, key, g[key]))

elif mode == "dex-diff-changed":
    d = obj(load(a[0]), "dex_diff changed")
    methods = counts(d.get("methods"), "dex_diff.methods")
    fields = counts(d.get("fields"), "dex_diff.fields")
    classes = counts(d.get("classes"), "dex_diff.classes")
    total = 0
    for key in ("added", "removed", "changed"):
        total += methods.get(key, 0) or 0
    if total == 0:
        die("modified DEX reports no method changes")
    if (fields.get("added", 0) or 0) < 1:
        die("modified DEX reports no added field")
    if (classes.get("added", 0) or 0) != 0:
        die("modified DEX should not report an added class")
    for group, name in ((methods, "methods"), (fields, "fields")):
        for key in ("added", "removed", "changed"):
            if (group.get(key, 0) or 0) > 0:
                examples = group.get(key + "_examples", [])
                if not examples:
                    die("%s.%s_examples is empty despite a nonzero count"
                        % (name, key))

elif mode == "dex-error":
    d = obj(load(a[0]), "dex error")
    s(d.get("error"), "dex error message")
    if "status" in d and d["status"] is not None:
        eq(i(d["status"], "dex error status"), 1, "dex error status")

elif mode == "verify-apk":
    d = obj(load(a[0]), "verify_apk")
    status_zero(d, "verify_apk")
    eq(i(d.get("zip_ok"), "verify_apk.zip_ok"), 1, "verify_apk.zip_ok")
    eq(i(d.get("v2"), "verify_apk.v2"), 1, "verify_apk.v2")
    i(d.get("cert_count"), "verify_apk.cert_count", 1)
    sha = s(d.get("cert_sha256"), "verify_apk.cert_sha256")
    if not re.fullmatch(r"[0-9a-fA-F]{64}", sha):
        die("cert_sha256 is not 64 hex characters: %r" % sha)
    s(d.get("cert_subject"), "verify_apk.cert_subject")

elif mode == "verify-tampered":
    d = obj(load(a[0]), "verify_apk tampered")
    zip_ok = i(d.get("zip_ok"), "tampered.zip_ok")
    v2 = i(d.get("v2"), "tampered.v2")
    if zip_ok == 1 and v2 == 1:
        die("tampered APK still reports both zip_ok=1 and v2=1")

elif mode == "verify-alias":
    base = obj(load(a[0]), "verify_apk base")
    alias = obj(load(a[1]), "apk_verify alias")
    status_zero(alias, "apk_verify alias")
    eq(alias.get("cert_sha256"), base.get("cert_sha256"),
       "apk_verify.cert_sha256")
    eq(alias.get("zip_ok"), base.get("zip_ok"), "apk_verify.zip_ok")
    eq(alias.get("v2"), base.get("v2"), "apk_verify.v2")

elif mode == "verify-error":
    d = obj(load(a[0]), "verify error")
    eq(i(d.get("status"), "verify error status"), 1, "verify error status")
    s(d.get("error"), "verify error message")

elif mode == "metrics":
    log, offset, tool = a[0], int(a[1]), a[2]
    try:
        with open(log, "rb") as fh:
            fh.seek(offset)
            chunk = fh.read().decode("utf-8", "replace")
    except OSError as exc:
        die("cannot read %s: %s" % (log, exc))
    records = []
    for line in chunk.splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            rec = json.loads(line)
        except Exception:
            continue
        if isinstance(rec, dict) and rec.get("event") == "tool_metrics":
            records.append(rec)
    if not records:
        die("no new tool_metrics line after byte offset %d" % offset)
    rec = records[-1]
    details = rec.get("details")
    if not isinstance(details, str):
        die("tool_metrics.details is not a JSON string")
    try:
        det = json.loads(details)
    except Exception as exc:
        die("tool_metrics details is not valid JSON: %s" % exc)
    det = obj(det, "tool_metrics details")
    eq(s(det.get("tool"), "details.tool"), tool, "details.tool")
    for key in ("wall_ms", "cpu_ms", "rss_kb"):
        i(det.get(key), "details.%s" % key, 0)
    if i(det.get("rss_kb"), "details.rss_kb", 0) == 0:
        die("details.rss_kb is zero")

elif mode == "dump":
    d = obj(load(a[0]), "dump result")
    text = s(d.get("dump"), "dump")
    if a[1] not in text:
        die("dump does not contain %r" % a[1])

elif mode == "error-json":
    d = obj(load(a[0]), "error result")
    s(d.get("error"), "error message")

elif mode == "samehash":
    def digest(path):
        h = hashlib.sha256()
        with open(path, "rb") as fh:
            for block in iter(lambda: fh.read(1 << 20), b""):
                h.update(block)
        return h.hexdigest()
    try:
        h1, h2 = digest(a[0]), digest(a[1])
    except OSError as exc:
        die("cannot hash archives: %s" % exc)
    if h1 != h2:
        die("archives differ: %s != %s" % (h1, h2))
    if os.path.getsize(a[0]) == 0:
        die("archive is empty")

else:
    die("unknown check mode %r" % mode)
PYCHECK

PASS=0
FAIL=0
SKIP=0
N=0
TOOL_RC=0

ok() {
    N=$((N + 1)); PASS=$((PASS + 1))
    printf 'ok %d - %s\n' "$N" "$1"
}

not_ok() {
    N=$((N + 1)); FAIL=$((FAIL + 1))
    printf 'not ok %d - %s\n' "$N" "$1"
    shift
    local line
    for line in "$@"; do
        [ -n "$line" ] && printf '#   %s\n' "$line"
    done
}

skip_check() {
    N=$((N + 1)); SKIP=$((SKIP + 1))
    printf 'ok %d - %s # SKIP %s\n' "$N" "$1" "${2:-}"
}

# Run one CLI tool invocation; stdout in $1, stderr next to it, rc in TOOL_RC.
run_tool() {
    local out=$1
    shift
    timeout 60 "$AGENT_EJ" tool "$@" >"$out" 2>"$out.err"
    TOOL_RC=$?
}

expect_rc() { # description expected
    if [ "$TOOL_RC" -eq "$2" ]; then
        ok "$1"
    else
        not_ok "$1" "exit $TOOL_RC (want $2)"
    fi
}

# JSON error paths may exit 0 (error reported in the body) or 1 (status field);
# either is accepted, but a signal/timeout is not.
expect_json_rc() { # description
    case $TOOL_RC in
        0|1) ok "$1" ;;
        *) not_ok "$1" "exit $TOOL_RC (want 0 or 1, not a crash)" ;;
    esac
}

json_check() { # description mode args...
    local desc=$1
    shift
    if timeout 60 python3 "$CHECK" "$@" >"$WORK/check.out" 2>&1; then
        ok "$desc"
    else
        local msg
        msg=$(<"$WORK/check.out")
        msg=${msg//$'\n'/ }
        not_ok "$desc" "${msg:0:400}"
    fi
}

printf '# == schema ==\n'
# `tools` is a CLI subcommand, not a tool invocation.
timeout 60 "$AGENT_EJ" tools >"$WORK/tools.json" 2>"$WORK/tools.err"
TOOL_RC=$?
expect_rc "agent-ej tools exits 0" 0
json_check "schema: every new tool exactly once; apk_verify is an execution alias, not a schema entry" \
    schema "$WORK/tools.json"
printf '# note: apk_verify is an execution-only alias of verify_apk; the schema exposes verify_apk only\n'

printf '# == sysinfo ==\n'
run_tool "$WORK/sysinfo.json" sysinfo interval_ms=0
expect_rc "sysinfo interval_ms=0 exits 0" 0
json_check "sysinfo: memory/ncpu/cpu.pct fields" sysinfo "$WORK/sysinfo.json"
run_tool "$WORK/sysinfo_cores.json" sysinfo interval_ms=0 cores=true
expect_rc "sysinfo cores=true exits 0" 0
json_check "sysinfo: cores length equals ncpu and values are 0..100" \
    sysinfo-cores "$WORK/sysinfo.json" "$WORK/sysinfo_cores.json"

printf '# == ELF ==\n'
if [ -x /bin/ls ]; then
    HOSTBITS=$(timeout 60 python3 -c 'import struct; print(struct.calcsize("P") * 8)')
    run_tool "$WORK/elf_info.json" elf_info path=/bin/ls
    expect_rc "elf_info /bin/ls exits 0" 0
    json_check "elf_info: class, sections, needed, section_list" \
        elf-info "$WORK/elf_info.json" "$HOSTBITS"

    run_tool "$WORK/elf_symbols.json" elf_symbols path=/bin/ls limit=5
    expect_rc "elf_symbols limit=5 exits 0" 0
    json_check "elf_symbols: count<=5, total>0, row shape" \
        elf-symbols "$WORK/elf_symbols.json"

    run_tool "$WORK/elf_needed.json" elf_needed path=/bin/ls
    expect_rc "elf_needed /bin/ls exits 0" 0
    json_check "elf_needed: soname and needed array" \
        elf-needed "$WORK/elf_needed.json"

    run_tool "$WORK/elf_strings.json" elf_strings path=/bin/ls min=6 limit=5
    expect_rc "elf_strings min=6 limit=5 exits 0" 0
    json_check "elf_strings: 5 unique strings with hex offsets" \
        elf-strings "$WORK/elf_strings.json" 6 5

    LS_ZIP="$WORK/elf_ls.zip"
    timeout 60 python3 - "$LS_ZIP" <<'PY'
import sys
import zipfile
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_STORED) as z:
    z.write("/bin/ls", "bin/ls")
PY
    run_tool "$WORK/elf_apk.json" elf_info apk="$LS_ZIP" entry=bin/ls
    expect_rc "elf_info apk+entry exits 0" 0
    json_check "elf_info: reads an ELF from a ZIP entry" \
        elf-info-zip "$WORK/elf_apk.json" "$LS_ZIP" bin/ls "$HOSTBITS"

    run_tool "$WORK/elf_apk_missing.json" elf_info apk="$LS_ZIP" entry=nope
    expect_rc "elf_info missing archive entry exits 1" 1
    json_check "elf_info: missing entry reports status 1" \
        elf-error "$WORK/elf_apk_missing.json"
else
    skip_check "ELF tools on /bin/ls" "no /bin/ls on this host"
fi

run_tool "$WORK/elf_missing.json" elf_info path=/no/such/elf-file
expect_rc "elf_info nonexistent path exits 1" 1
json_check "elf_info: nonexistent path reports status 1" \
    elf-error "$WORK/elf_missing.json"

printf '# == ZIP ==\n'
ZIP_SRC="$WORK/zip/src"
ZIP1="$WORK/zip/one.zip"
ZIP2="$WORK/zip/two.zip"
mkdir -p "$ZIP_SRC/sub" "$ZIP_SRC/.hidden"
printf 'hello world\n' >"$ZIP_SRC/a.txt"
printf 'nested data\n' >"$ZIP_SRC/sub/b.txt"
printf 'secret\n' >"$ZIP_SRC/.hidden/c.txt"
printf 'dot file\n' >"$ZIP_SRC/.dotfile"

run_tool "$WORK/zip_create1.json" zip_create dir="$ZIP_SRC" out="$ZIP1"
expect_rc "zip_create exits 0" 0
json_check "zip_create: four files, no skips" \
    zip-create "$WORK/zip_create1.json" "$ZIP1" 4
run_tool "$WORK/zip_create2.json" zip_create dir="$ZIP_SRC" out="$ZIP2"
expect_rc "zip_create (second run) exits 0" 0
json_check "zip_create is deterministic (identical sha256)" \
    samehash "$ZIP1" "$ZIP2"

run_tool "$WORK/zip_list.json" zip_list path="$ZIP1"
expect_rc "zip_list exits 0" 0
json_check "zip_list: count and nested/hidden entry names" \
    zip-list "$WORK/zip_list.json" 4

run_tool "$WORK/zip_info.json" zip_info path="$ZIP1"
expect_rc "zip_info exits 0" 0
json_check "zip_info: totals, ratio and clean unsafe_paths" \
    zip-info "$WORK/zip_info.json" 4 0

run_tool "$WORK/zip_test.json" zip_test path="$ZIP1"
expect_rc "zip_test (clean) exits 0" 0
json_check "zip_test: every entry verifies" \
    zip-test-ok "$WORK/zip_test.json" 4

OUT1="$WORK/zip/out1"
run_tool "$WORK/zip_extract.json" zip_extract path="$ZIP1" out="$OUT1"
expect_rc "zip_extract exits 0" 0
json_check "zip_extract: four files, no skips" \
    zip-extract "$WORK/zip_extract.json" 4
if timeout 60 cmp -s "$ZIP_SRC/a.txt" "$OUT1/a.txt" &&
   timeout 60 cmp -s "$ZIP_SRC/sub/b.txt" "$OUT1/sub/b.txt" &&
   timeout 60 cmp -s "$ZIP_SRC/.hidden/c.txt" "$OUT1/.hidden/c.txt" &&
   timeout 60 cmp -s "$ZIP_SRC/.dotfile" "$OUT1/.dotfile"; then
    ok "zip_extract: contents are byte-identical"
else
    not_ok "zip_extract: contents are byte-identical"
fi

UNSAFE_ZIP="$WORK/zip/unsafe.zip"
timeout 60 python3 - "$UNSAFE_ZIP" <<'PY'
import sys
import zipfile
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("ok.txt", "ok\n")
    z.writestr("../escape.txt", "pwned\n")
    z.writestr("/abs.txt", "abs\n")
PY
run_tool "$WORK/zip_info_unsafe.json" zip_info path="$UNSAFE_ZIP"
expect_rc "zip_info (unsafe archive) exits 0" 0
json_check "zip_info: crafted archive reports unsafe_paths>=1" \
    zip-info "$WORK/zip_info_unsafe.json" 3 1

SLIP_SANDBOX="$WORK/zipslip"
SLIP_OUT="$SLIP_SANDBOX/out"
mkdir -p "$SLIP_OUT"
run_tool "$WORK/zip_extract_unsafe.json" zip_extract \
    path="$UNSAFE_ZIP" out="$SLIP_OUT"
expect_rc "zip_extract (unsafe archive) exits 0" 0
json_check "zip_extract: zip-slip entries are skipped, not written" \
    zip-extract-unsafe "$WORK/zip_extract_unsafe.json" "$SLIP_OUT" "$SLIP_SANDBOX"

CORRUPT_ZIP="$WORK/zip/corrupt.zip"
timeout 60 python3 - "$CORRUPT_ZIP" <<'PY'
import sys
import zipfile
path = sys.argv[1]
with zipfile.ZipFile(path, "w", zipfile.ZIP_STORED) as z:
    z.writestr("data.txt", "CORRUPTME-0123456789\n")
raw = bytearray(open(path, "rb").read())
at = raw.find(b"CORRUPTME")
if at < 0:
    raise SystemExit("fixture: stored payload not found")
raw[at] ^= 0xFF
with open(path, "wb") as fh:
    fh.write(raw)
PY
run_tool "$WORK/zip_test_bad.json" zip_test path="$CORRUPT_ZIP"
expect_json_rc "zip_test (corrupt) returns a JSON report"
json_check "zip_test: one corrupt stored entry -> bad_count>0" \
    zip-test-bad "$WORK/zip_test_bad.json"

run_tool "$WORK/zip_create_bad.json" zip_create dir=/no/such/dir out="$WORK/zip/x.zip"
expect_json_rc "zip_create missing dir returns a JSON report"
json_check "zip_create: missing source directory reports an error" \
    zip-error "$WORK/zip_create_bad.json"

run_tool "$WORK/zip_extract_bad.json" zip_extract \
    path="$ZIP1" out="$WORK/zip/out_missing" entry=nope
expect_json_rc "zip_extract missing entry returns a JSON report"
json_check "zip_extract: missing entry reports an error" \
    zip-error "$WORK/zip_extract_bad.json"

ALIGNED_ZIP="$WORK/zip/aligned.zip"
run_tool "$WORK/zipalign.json" zipalign in="$ZIP1" out="$ALIGNED_ZIP" align=4
expect_rc "zipalign exits 0" 0
json_check "zipalign: reports success and writes the output" \
    zipalign "$WORK/zipalign.json" "$ALIGNED_ZIP"
run_tool "$WORK/zip_test_aligned.json" zip_test path="$ALIGNED_ZIP"
expect_rc "zipalign output re-opens as a ZIP" 0
json_check "zip_test: aligned archive still verifies" \
    zip-test-ok "$WORK/zip_test_aligned.json" 4

printf '# == DEX ==\n'
DEX_A_DIR="$WORK/dex/a"
DEX_B_DIR="$WORK/dex/b"
mkdir -p "$DEX_A_DIR/com/example" "$DEX_B_DIR/com/example"
cat >"$DEX_A_DIR/com/example/Main.smali" <<'SMALI'
.class public Lcom/example/Main;
.super Ljava/lang/Object;

.field public static name:Ljava/lang/String;
.field private count:I

.method public constructor <init>()V
    .locals 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    const/4 v0, 0x0
    iput v0, p0, Lcom/example/Main;->count:I
    return-void
.end method

.method public static helper(I)I
    .locals 1
    add-int/lit8 v0, p0, 0x1
    return v0
.end method

.method public static run(I)V
    .locals 3
    const-string v0, "hello-re"
    sput-object v0, Lcom/example/Main;->name:Ljava/lang/String;
    if-eqz p0, :cond_zero
    invoke-static {p0}, Lcom/example/Main;->helper(I)I
    move-result v1
    goto :done
    :cond_zero
    const/4 v1, 0x0
    :done
    packed-switch p0, :pswitch_data
    :pswitch_0
    return-void
    :pswitch_data
    .packed-switch 0x0
        :pswitch_0
    .end packed-switch
.end method

.method public static guarded()V
    .locals 1
    :try_start
    const/4 v0, 0x1
    :try_end
    .catch Ljava/lang/Exception; {:try_start .. :try_end} :handler
    return-void
    :handler
    move-exception v0
    return-void
.end method
SMALI
cat >"$DEX_A_DIR/com/example/Other.smali" <<'SMALI'
.class public Lcom/example/Other;
.super Ljava/lang/Object;

.field public static tag:Ljava/lang/String;

.method public static greet()Ljava/lang/String;
    .locals 1
    const-string v0, "other-class"
    return-object v0
.end method
SMALI
cp -r "$DEX_A_DIR/com" "$DEX_B_DIR/"
cat >"$DEX_B_DIR/com/example/Other.smali" <<'SMALI'
.class public Lcom/example/Other;
.super Ljava/lang/Object;

.field public static tag:Ljava/lang/String;
.field public static extra:I

.method public static greet()Ljava/lang/String;
    .locals 1
    const-string v0, "other-class-v2"
    return-object v0
.end method

.method public static added()V
    .locals 0
    return-void
.end method
SMALI

DEX_A="$WORK/dex/a.dex"
DEX_B="$WORK/dex/b.dex"
run_tool "$WORK/dex_asm_a.json" smali_assemble src_dir="$DEX_A_DIR" out_dex="$DEX_A"
expect_rc "smali_assemble fixture A exits 0" 0
json_check "smali_assemble: status/output and DEX magic" \
    smali-assemble "$WORK/dex_asm_a.json" "$DEX_A"
run_tool "$WORK/dex_asm_b.json" smali_assemble src_dir="$DEX_B_DIR" out_dex="$DEX_B"
expect_rc "smali_assemble fixture B exits 0" 0

run_tool "$WORK/dex_stats.json" dex_stats path="$DEX_A"
expect_rc "dex_stats exits 0" 0
json_check "dex_stats: 2 classes, methods/strings/try blocks present" \
    dex-stats "$WORK/dex_stats.json"

run_tool "$WORK/dex_find.json" dex_refs path="$DEX_A" find=helper
expect_rc "dex_refs find=helper exits 0" 0
json_check "dex_refs find: substring search finds the helper method" \
    dex-refs-find "$WORK/dex_find.json" helper 'Lcom/example/Main;->helper(I)I'

run_tool "$WORK/dex_callees.json" dex_refs path="$DEX_A" "class=Lcom/example/Main;"
expect_rc "dex_refs class=... exits 0" 0
json_check "dex_refs callees: run() calls helper()" \
    dex-refs-callees "$WORK/dex_callees.json" 'Lcom/example/Main;' \
    'Lcom/example/Main;->run(I)V' 'Lcom/example/Main;->helper(I)I'

run_tool "$WORK/dex_callers.json" dex_refs path="$DEX_A" \
    "method=Lcom/example/Main;->helper(I)I"
expect_rc "dex_refs method=... exits 0" 0
json_check "dex_refs callers: run() is listed as a caller" \
    dex-refs-callers "$WORK/dex_callers.json" \
    'Lcom/example/Main;->helper(I)I' 'Lcom/example/Main;->run(I)V'

run_tool "$WORK/dex_diff_same.json" dex_diff path="$DEX_A" path_b="$DEX_A"
expect_rc "dex_diff same file exits 0" 0
json_check "dex_diff: identical DEX has zero changes" \
    dex-diff-zero "$WORK/dex_diff_same.json"

run_tool "$WORK/dex_diff_changed.json" dex_diff path="$DEX_A" path_b="$DEX_B"
expect_rc "dex_diff modified DEX exits 0" 0
json_check "dex_diff: modified class shows added/changed members" \
    dex-diff-changed "$WORK/dex_diff_changed.json"

if [ -f /etc/hostname ]; then
    INVALID_DEX=/etc/hostname
else
    INVALID_DEX="$WORK/not.dex"
    printf 'this is not a dex file\n' >"$INVALID_DEX"
fi
run_tool "$WORK/dex_bad.json" dex_stats path="$INVALID_DEX"
case $TOOL_RC in
    124|134|139)
        not_ok "dex_stats invalid input does not crash" "exit $TOOL_RC"
        ;;
    *)
        ok "dex_stats invalid input does not crash"
        ;;
esac
json_check "dex_stats: invalid input returns an error JSON object" \
    dex-error "$WORK/dex_bad.json"

printf '# == verify_apk ==\n'
APK="$ROOT/android/app/build/outputs/apk/debug/app-debug.apk"
if [ -f "$APK" ]; then
    run_tool "$WORK/verify.json" verify_apk path="$APK"
    expect_rc "verify_apk exits 0" 0
    json_check "verify_apk: zip_ok/v2/cert_sha256/cert_subject" \
        verify-apk "$WORK/verify.json"

    TAMPERED="$WORK/tampered.apk"
    timeout 60 cp "$APK" "$TAMPERED" &&
        printf 'TAMPERED-BY-TEST' >>"$TAMPERED"
    run_tool "$WORK/verify_tampered.json" verify_apk path="$TAMPERED"
    expect_json_rc "verify_apk tampered copy returns a JSON report"
    json_check "verify_apk: tampered copy is not both zip_ok=1 and v2=1" \
        verify-tampered "$WORK/verify_tampered.json"

    run_tool "$WORK/verify_alias.json" apk_verify path="$APK"
    expect_rc "apk_verify alias exits 0" 0
    json_check "apk_verify: execution alias matches verify_apk" \
        verify-alias "$WORK/verify.json" "$WORK/verify_alias.json"
else
    skip_check "verify_apk fixture" "app-debug.apk not built"
    skip_check "verify_apk tampered copy" "app-debug.apk not built"
    skip_check "apk_verify alias" "app-debug.apk not built"
fi

run_tool "$WORK/verify_missing.json" verify_apk path=/no/such.apk
expect_rc "verify_apk missing file exits 1" 1
json_check "verify_apk: missing file reports status 1" \
    verify-error "$WORK/verify_missing.json"

printf '# == metrics ==\n'
METRICS_DIR="$WORK/metrics"
METRICS_LOG="$METRICS_DIR/agent-ej.log"
mkdir -p "$METRICS_DIR"
BEFORE=0
[ -f "$METRICS_LOG" ] && BEFORE=$(timeout 60 stat -c %s "$METRICS_LOG")
(
    cd "$METRICS_DIR" &&
        EJ_METRICS=1 timeout 60 "$AGENT_EJ" tool sysinfo interval_ms=0 \
            >"$METRICS_DIR/sysinfo.json" 2>"$METRICS_DIR/sysinfo.err"
)
TOOL_RC=$?
expect_rc "EJ_METRICS=1 sysinfo exits 0" 0
AFTER=0
[ -f "$METRICS_LOG" ] && AFTER=$(timeout 60 stat -c %s "$METRICS_LOG")
if [ "$AFTER" -gt "$BEFORE" ]; then
    ok "EJ_METRICS appends to agent-ej.log"
else
    not_ok "EJ_METRICS appends to agent-ej.log" \
        "size $BEFORE -> $AFTER"
fi
json_check "EJ_METRICS: new tool_metrics line with nested details JSON" \
    metrics "$METRICS_LOG" "$BEFORE" sysinfo

printf '# == aliases / back-compat ==\n'
if [ -f "$APK" ]; then
    run_tool "$WORK/analyze_apk.json" analyze_apk path="$APK"
    expect_rc "existing analyze_apk still dispatches" 0
    json_check "analyze_apk: returns its dump payload" \
        dump "$WORK/analyze_apk.json" "APK:"
else
    run_tool "$WORK/read_dex.json" read_dex path="$DEX_A"
    expect_rc "existing read_dex still dispatches" 0
    json_check "read_dex: returns its dump payload" \
        dump "$WORK/read_dex.json" "DEX:"
fi

run_tool "$WORK/no_such_tool.json" no_such_tool
case $TOOL_RC in
    124|134|139)
        not_ok "unknown tool returns a clean JSON error" "exit $TOOL_RC"
        ;;
    *)
        json_check "unknown tool returns a clean JSON error" \
            error-json "$WORK/no_such_tool.json"
        ;;
esac

printf '# summary: %d checks, %d passed, %d failed, %d skipped\n' \
    "$N" "$PASS" "$FAIL" "$SKIP"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
