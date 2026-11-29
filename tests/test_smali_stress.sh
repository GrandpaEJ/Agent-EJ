#!/usr/bin/env bash
# Stress, round-trip and robustness regressions for the native Smali -> DEX
# assembler (AGENTS.md §7b).
#
#   1. Generate N=300 classes x 20 methods with const-strings and an invoke
#      chain, assemble under `timeout 120`, measure wall time and max RSS.
#   2. Disassemble the DEX back with `read_dex out_dir=...`, assert the class
#      set and method count survive.
#   3. Re-assemble the disassembled tree, disassemble again and repeat the
#      class/method assertions (native round-trip).
#   4. Unicode/$/$$/300-char identifiers, a 255-register method and deep
#      if/switch chains.
#   5. Regression fixtures for robustness defects found by the fuzzer:
#      malformed `.catch` (SIGSEGV), compact numeric array initializer
#      (methods silently dropped), ~100k-deep annotation value recursion
#      (stack overflow), and an undefined branch label (silent self-loop).
#
# Usage:
#   tests/test_smali_stress.sh [path-to-agent-ej]
#   N=300 tests/test_smali_stress.sh
#
# Temp work lives under /tmp/opencode/smalifuzz-work/stress.XXXXXX and is
# removed on exit. Nothing is written into the repository.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
AGENTX="${1:-$ROOT/agent-ej}"
N="${N:-300}"
BASE="/tmp/opencode/smalifuzz-work"
RSS_LIMIT_KIB=262144
ASSEMBLE_TIMEOUT=120

if [ ! -x "$AGENTX" ]; then
    echo "SKIP: $AGENTX is not executable"
    exit 0
fi
if ! command -v python3 >/dev/null 2>&1; then
    echo "SKIP: python3 is required"
    exit 0
fi
case "$N" in
    ''|*[!0-9]*) echo "FATAL: N must be a positive integer (got '$N')" >&2; exit 2 ;;
esac
[ "$N" -gt 0 ] || { echo "FATAL: N must be > 0" >&2; exit 2; }
N=$((10#$N))

mkdir -p "$BASE"
W="$(mktemp -d "$BASE/stress.XXXXXX")"
trap 'rm -rf "$W"' EXIT

PASS=0
FAIL=0
ok()   { PASS=$((PASS + 1)); printf '  ok   - %s\n' "$1"; }
fail() { FAIL=$((FAIL + 1)); printf '  FAIL - %s\n' "$1"; }
note() { printf '  note - %s\n' "$1"; }

# ---------------------------------------------------------------------------
# Measurement helpers: prefer GNU time, then busybox time -v, then Python.
# (/usr/bin/time is absent on some minimal systems.)
# ---------------------------------------------------------------------------
cat > "$W/metrics.py" <<'PY'
import os, re, sys
path = sys.argv[1]
try:
    text = open(path, errors="replace").read()
except OSError:
    print("0 0")
    sys.exit(0)
lines = [l.strip() for l in text.splitlines() if l.strip()]
if lines:
    parts = lines[-1].split()
    if len(parts) == 2:
        try:
            float(parts[0])
            int(parts[1])
            print(parts[0], parts[1])
            sys.exit(0)
        except ValueError:
            pass
m = re.search(r"Elapsed \(wall clock\) time[^:]*:\s*(.+)", text)
wall = 0.0
if m:
    t = m.group(1).strip()
    if ":" in t and "h" not in t and "s" not in t:
        bits = [float(x) for x in t.split(":")]
        for b in bits:
            wall = wall * 60 + b
    else:
        for val, unit in re.findall(r"([0-9.]+)\s*([hms])", t):
            wall += float(val) * {"h": 3600, "m": 60, "s": 1}[unit]
r = re.search(r"Maximum resident set size \(kbytes\):\s*(\d+)", text)
rss = int(r.group(1)) if r else 0
print("%.2f %d" % (wall, rss))
PY

cat > "$W/measure.py" <<'PY'
# Fallback when neither GNU time nor busybox time is available. Direct child
# RSS only (good enough for the assembler, which spawns no workers).
import resource, subprocess, sys, time
tf, out, err = sys.argv[1:4]
cmd = sys.argv[4:]
t0 = time.monotonic()
with open(out, "wb") as o, open(err, "wb") as e:
    rc = subprocess.call(cmd, stdout=o, stderr=e)
wall = time.monotonic() - t0
rss = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
with open(tf, "w") as f:
    f.write("%.2f %d\n" % (wall, rss))
sys.exit(rc)
PY

measure_run() { # <timefile> <stdout> <stderr> <cmd...>
    local tf="$1" out="$2" err="$3"
    shift 3
    if [ -x /usr/bin/time ]; then
        /usr/bin/time -f '%e %M' -o "$tf" "$@" >"$out" 2>"$err"
    elif command -v busybox >/dev/null 2>&1; then
        busybox time -v -o "$tf" "$@" >"$out" 2>"$err"
    else
        python3 "$W/measure.py" "$tf" "$out" "$err" "$@"
    fi
}

# ---------------------------------------------------------------------------
# DEX magic / size helpers
# ---------------------------------------------------------------------------
dex_magic_ok() {
    [ -s "$1" ] || return 1
    [ "$(od -An -tx1 -N4 "$1" 2>/dev/null | tr -d ' \n')" = "6465780a" ]
}

json_class_count() {
    python3 - "$1" <<'PY'
import json, sys
try:
    d = json.load(open(sys.argv[1]))
except Exception:
    print("-1")
    raise SystemExit(0)
v = d.get("class_count", -1)
print(v if isinstance(v, int) else -1)
PY
}

# Class set + method count check for the generated N-class project.
cat > "$W/verify_tree.py" <<'PY'
import os, re, sys
root, n, exp_methods = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
classes, methods = set(), 0
for base, _dirs, files in os.walk(root):
    for name in files:
        if not name.endswith(".smali"):
            continue
        text = open(os.path.join(base, name), errors="replace").read()
        m = re.search(r"^\.class\b.*?(L[^;\s]+;)", text, re.M)
        if m:
            classes.add(m.group(1))
        methods += len(re.findall(r"^\.method\s", text, re.M))
expected = {"Lpkg/C%d;" % i for i in range(n)}
missing = sorted(expected - classes)
extra = sorted(classes - expected)
print("classes=%d methods=%d missing=%d extra=%d" %
      (len(classes), methods, len(missing), len(extra)))
if missing:
    print("missing e.g.: " + ", ".join(missing[:5]))
if extra:
    print("unexpected e.g.: " + ", ".join(extra[:5]))
raise SystemExit(0 if not missing and not extra and methods == exp_methods else 1)
PY

# ---------------------------------------------------------------------------
# Generate the large project.
# ---------------------------------------------------------------------------
echo "== smali assembler stress =="
echo "  agent: $AGENTX"
if command -v sha256sum >/dev/null 2>&1; then
    echo "  sha256: $(sha256sum "$AGENTX" | cut -c1-16)"
fi
echo "  N:     $N classes x 20 methods"
SRC="$W/big/smali"
mkdir -p "$SRC"

python3 - "$N" "$SRC" <<'PY'
import os, sys
n, root = int(sys.argv[1]), sys.argv[2]
pkg = os.path.join(root, "pkg")
os.makedirs(pkg, exist_ok=True)
for i in range(n):
    L = [
        ".class public final Lpkg/C%d;" % i,
        ".super Ljava/lang/Object;",
        '.source "C%d.java"' % i,
        "",
        '.field public static final NAME:Ljava/lang/String; = "C%d"' % i,
        ".field public static index:I = 0x%x" % i,
        "",
    ]
    for j in range(19):
        L += [
            ".method public static m%d(I)I" % j,
            "    .registers 3",
            '    const-string v0, "pkg/C%d/m%d/payload-%d-%d"' % (i, j, i, j),
            "    add-int/lit8 v1, p0, 0x%x" % ((j % 8) + 1),
            "    return v1",
            ".end method",
            "",
        ]
    L += [".method public static chain()I", "    .registers 1"]
    if i + 1 < n:
        L += [
            "    invoke-static {}, Lpkg/C%d;->chain()I" % (i + 1),
            "    move-result v0",
        ]
    else:
        L += ["    const/4 v0, 0x1"]
    L += ["    return v0", ".end method"]
    with open(os.path.join(pkg, "C%d.smali" % i), "w") as f:
        f.write("\n".join(L) + "\n")
PY

files_gen="$(find "$SRC" -name '*.smali' | wc -l)"
echo "  source: $files_gen files, $(du -sh "$SRC" | cut -f1)"
if [ "$files_gen" -ne "$N" ]; then
    fail "generator wrote $files_gen files, expected $N"
fi

# ---------------------------------------------------------------------------
# 1. Assemble and measure.
# ---------------------------------------------------------------------------
DEX="$W/big/out.dex"
TF="$W/big/time.txt"
measure_run "$TF" "$W/big/stdout" "$W/big/stderr" \
    timeout -k 5 "${ASSEMBLE_TIMEOUT}s" "$AGENTX" tool smali_assemble \
    src_dir="$SRC" out_dex="$DEX"
asm_rc=$?
read -r ELAPSED RSS <<<"$(python3 "$W/metrics.py" "$TF")"
echo "  assemble: rc=$asm_rc wall=${ELAPSED}s maxrss=${RSS}KiB"

if [ "$asm_rc" -eq 0 ]; then
    ok "large project assembles (rc=0)"
else
    fail "large project assembly failed (rc=$asm_rc)"
    head -20 "$W/big/stdout" "$W/big/stderr"
fi

if dex_magic_ok "$DEX"; then
    DEX_SIZE="$(wc -c < "$DEX")"
    ok "large DEX has dex\\n magic ($DEX_SIZE bytes)"
else
    DEX_SIZE=0
    fail "large DEX missing or bad magic"
fi

if [ "$RSS" -gt 0 ] && [ "$RSS" -lt "$RSS_LIMIT_KIB" ]; then
    ok "max RSS ${RSS} KiB < ${RSS_LIMIT_KIB} KiB"
elif [ "$RSS" -eq 0 ]; then
    fail "could not measure max RSS"
else
    fail "max RSS ${RSS} KiB >= ${RSS_LIMIT_KIB} KiB"
fi

if [ "$asm_rc" -ne 0 ] || [ "$DEX_SIZE" -eq 0 ]; then
    echo ""
    printf '== summary: pass=%d fail=%d (stress aborted: no DEX) ==\n' "$PASS" "$FAIL"
    printf '== measured: classes=%d methods=%d dex_bytes=0 wall=%ss rss=%sKiB ==\n' \
        "$N" "$((N * 20))" "$ELAPSED" "$RSS"
    exit 1
fi

# ---------------------------------------------------------------------------
# 2. Disassemble and verify.
# ---------------------------------------------------------------------------
DIS="$W/big/dis"
timeout -k 5 120 "$AGENTX" tool read_dex path="$DEX" out_dir="$DIS" \
    >"$W/big/dis.json" 2>"$W/big/dis.err"
dis_rc=$?
if [ "$dis_rc" -eq 0 ]; then
    ok "read_dex disassembles the DEX"
else
    fail "read_dex failed (rc=$dis_rc)"
    head -10 "$W/big/dis.json" "$W/big/dis.err"
fi

dis_count="$(json_class_count "$W/big/dis.json")"
if [ "$dis_count" -eq "$N" ]; then
    ok "read_dex reports class_count=$N"
else
    fail "read_dex reports class_count=$dis_count (expected $N)"
fi

if [ -d "$DIS" ]; then
    if verify_out="$(python3 "$W/verify_tree.py" "$DIS" "$N" "$((N * 20))")"; then
        ok "disassembled tree: $verify_out"
    else
        fail "disassembled tree mismatch: $verify_out"
    fi
else
    fail "read_dex produced no output directory"
fi

# ---------------------------------------------------------------------------
# 3. Round-trip: reassemble the disassembled tree.
# ---------------------------------------------------------------------------
DEX2="$W/big/out2.dex"
timeout -k 5 120 "$AGENTX" tool smali_assemble src_dir="$DIS" out_dex="$DEX2" \
    >"$W/big/reasm.out" 2>"$W/big/reasm.err"
re_rc=$?
if [ "$re_rc" -eq 0 ] && dex_magic_ok "$DEX2"; then
    ok "re-assembled DEX (rc=0, $(wc -c < "$DEX2") bytes)"
else
    fail "re-assembly failed (rc=$re_rc)"
    head -10 "$W/big/reasm.out" "$W/big/reasm.err"
fi

if dex_magic_ok "$DEX2"; then
    DIS2="$W/big/dis2"
    timeout -k 5 120 "$AGENTX" tool read_dex path="$DEX2" out_dir="$DIS2" \
        >"$W/big/dis2.json" 2>"$W/big/dis2.err"
    dis2_rc=$?
    dis2_count="$(json_class_count "$W/big/dis2.json")"
    if [ "$dis2_rc" -eq 0 ] && [ "$dis2_count" -eq "$N" ] && [ -d "$DIS2" ]; then
        if verify2="$(python3 "$W/verify_tree.py" "$DIS2" "$N" "$((N * 20))")"; then
            ok "round-trip tree: $verify2"
        else
            fail "round-trip tree mismatch: $verify2"
        fi
    else
        fail "round-trip disasm failed (rc=$dis2_rc, class_count=$dis2_count)"
    fi
    if cmp -s "$DEX" "$DEX2"; then
        note "DEX byte-identical after native disasm -> assemble round-trip"
    else
        note "DEX differs after round-trip ($(wc -c < "$DEX") vs $(wc -c < "$DEX2") bytes)"
    fi
fi

# ---------------------------------------------------------------------------
# 4. Unicode / edge identifiers, 255 registers, deep control flow.
# ---------------------------------------------------------------------------
EDGE="$W/edge"
mkdir -p "$EDGE/smali/pkg"
python3 - "$EDGE" <<'PY'
import os, sys
root = sys.argv[1]
long_class = "Lpkg/" + "L" * 300 + ";"
long_method = "m" + "x" * 300
long_field = "f" + "y" * 300
L = [
    ".class public final Lpkg/\u00c9dgy$$Cl\u00e4ss;",
    ".super Ljava/lang/Object;",
    '.source "\u00c9dgy.java"',
    "",
    ".field public static " + long_field + ":I = 0x7f",
    ".field public static f\u00efeld$$x:I = 0x1",
    '.field public static uni$code:Ljava/lang/String; = "' + "S" * 300 + '"',
    "",
    ".method public static " + long_method + "(I)I",
    "    .registers 4",
    '    .param p0, "\u00e9"',
    "    const/16 v0, 0x7fff",
    "    add-int v1, p0, v0",
    "    return v1",
    ".end method",
    "",
    ".method public static regs255(I)I",
    "    .registers 255",
    "    const/16 v254, 0x7fff",
    "    move/16 v253, v254",
    "    return v254",
    ".end method",
    "",
    ".method public static m\u00e9thod$1()V",
    "    .registers 1",
    "    return-void",
    ".end method",
    "",
    ".method public static deepIf(I)I",
    "    .registers 3",
    "    const/4 v0, 0x0",
]
for k in range(200):
    L += [
        "    if-eqz p0, :l%d" % k,
        "    add-int/lit8 v0, v0, 0x1",
        "    :l%d" % k,
    ]
L += ["    return v0", ".end method", ""]
L += [".method public static deepSwitch(I)I", "    .registers 3",
      "    packed-switch p0, :sw"]
for k in range(64):
    L += ["    :case%d" % k, "    const/4 v0, 0x%x" % (k % 8), "    goto :done"]
L += ["    :sw", "    .packed-switch 0x0"]
for k in range(64):
    L += ["        :case%d" % k]
L += ["    .end packed-switch", "    :done", "    return v0", ".end method"]
with open(os.path.join(root, "smali/pkg/Edge.smali"), "w", encoding="utf-8") as f:
    f.write("\n".join(L) + "\n")
with open(os.path.join(root, "smali/pkg/Long.smali"), "w") as f:
    f.write(".class public final %s\n.super Ljava/lang/Object;\n" % long_class)
PY

EDGE_DEX="$EDGE/out.dex"
timeout -k 3 30 "$AGENTX" tool smali_assemble src_dir="$EDGE/smali" out_dex="$EDGE_DEX" \
    >"$EDGE/out" 2>"$EDGE/err"
edge_rc=$?
edge_reason=""
if [ "$edge_rc" -eq 124 ] || [ "$edge_rc" -eq 137 ]; then
    edge_reason="timeout"
elif [ "$edge_rc" -gt 128 ]; then
    edge_reason="signal $((edge_rc - 128))"
fi

if [ -n "$edge_reason" ]; then
    fail "edge identifiers: $edge_reason (rc=$edge_rc)"
elif [ "$edge_rc" -eq 0 ] && dex_magic_ok "$EDGE_DEX"; then
    ok "edge identifiers assemble (rc=0, $(wc -c < "$EDGE_DEX") bytes)"
    EDGE_DIS="$EDGE/dis"
    timeout -k 3 30 "$AGENTX" tool read_dex path="$EDGE_DEX" out_dir="$EDGE_DIS" \
        >"$EDGE/dis.json" 2>"$EDGE/dis.err"
    timeout -k 3 30 "$AGENTX" tool read_dex path="$EDGE_DEX" \
        >"$EDGE/dump.json" 2>"$EDGE/dump.err"
    edge_count="$(json_class_count "$EDGE/dis.json")"
    # Note: read_dex cannot create the 306-byte file name of the 300-char
    # class (NAME_MAX is 255), so validate that class through the dump.
    python3 - "$EDGE_DIS" "$EDGE/dump.json" >"$EDGE/check.txt" 2>&1 <<'PY'
import json, os, re, sys
root, dump_path = sys.argv[1], sys.argv[2]
dump = json.load(open(dump_path)).get("dump", "")
long_desc = "Lpkg/" + "L" * 300 + ";"
uni_desc = "Lpkg/\u00c9dgy$$Cl\u00e4ss;"
long_m = "m" + "x" * 300
descs, methods, fields = set(), [], []
for base, _d, files in os.walk(root):
    for name in files:
        if not name.endswith(".smali"):
            continue
        t = open(os.path.join(base, name), errors="replace").read()
        m = re.search(r"^\.class\b.*?(L[^;\s]+;)", t, re.M)
        if m:
            descs.add(m.group(1))
        methods += re.findall(r"^\.method\b.*?\s([^\s(]+)\(", t, re.M)
        fields += re.findall(r"^\.field\b.*?\s([^\s:]+):", t, re.M)
ok = (long_desc in dump and uni_desc in dump and
      uni_desc in descs and
      long_m in dump and
      "regs255" in methods and "deepIf" in methods and "deepSwitch" in methods and
      any(m.startswith("m\u00e9thod$") for m in methods) and
      any(m.startswith("mxxx") for m in methods) and
      any(f.startswith("fyyy") for f in fields))
print("dump_classes=%d files=%d methods=%d fields=%d %s" %
      (dump.count("\n  L") + (1 if dump.startswith("L") else 0),
       len(descs), len(methods), len(fields), "ok" if ok else "mismatch"))
raise SystemExit(0 if ok else 1)
PY
    edge_check_rc=$?
    edge_check="$(cat "$EDGE/check.txt")"
    if [ "$edge_count" -eq 2 ] && [ "$edge_check_rc" -eq 0 ] && [ -n "$edge_check" ]; then
        ok "edge disassembly: $edge_check"
    else
        fail "edge disassembly mismatch (class_count=$edge_count, $edge_check)"
    fi
elif [ "$edge_rc" -ge 1 ] && [ "$edge_rc" -le 128 ]; then
    # The spec allows a clean, specific rejection for a real format limit.
    if grep -qi 'error' "$EDGE/out" "$EDGE/err" 2>/dev/null; then
        note "edge identifiers cleanly rejected (rc=$edge_rc): $(head -1 "$EDGE/out")"
        ok "edge identifiers: clean rejection"
    else
        fail "edge identifiers: rc=$edge_rc without a diagnostic"
    fi
else
    fail "edge identifiers: rc=$edge_rc without a usable DEX"
fi

# ---------------------------------------------------------------------------
# 5a. Regression: malformed .catch directives dereferenced NULL labels and
#     crashed.  They must now be rejected through the normal syntax-error
#     path: nonzero, diagnostic, no signal and no output DEX.
# ---------------------------------------------------------------------------
check_catch() {
    local label="$1" directive="$2"
    local d="$W/regress/catch-$label"
    mkdir -p "$d/smali/a"
    cat > "$d/smali/a/Catch.smali" <<SMALI
.class public La/Catch;
.super Ljava/lang/Object;
.method public static m()V
    .registers 1
    :a
    nop
$directive
    return-void
.end method
SMALI
    { timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$d/smali" out_dex="$d/out.dex" \
        >"$d/out" 2>"$d/err"; } 2>>"$d/shell.err"
    local rc=$?
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
        fail "malformed .catch ($label): timeout (rc=$rc)"
    elif [ "$rc" -gt 128 ]; then
        fail "malformed .catch ($label): signal $((rc - 128)) (expected a clean rejection)"
    elif [ "$rc" -eq 0 ]; then
        fail "malformed .catch ($label): accepted (expected a syntax error)"
    elif grep -qi 'error' "$d/out" "$d/err" 2>/dev/null; then
        ok "malformed .catch ($label) cleanly rejected (rc=$rc)"
    else
        fail "malformed .catch ($label): rc=$rc without a diagnostic"
    fi
}

check_catch bare '    .catch'
check_catch norange '    .catch Ljava/lang/Exception; :a'
check_catch truncrange '    .catch Ljava/lang/Exception; {:a .. :b'
check_catch undeflabels '    .catch Ljava/lang/Exception; {:nope .. :nada} :missing'

# The parser must still accept a complete directive unchanged.
CATCHOK="$W/regress/catch-valid"
mkdir -p "$CATCHOK/smali/a"
cat > "$CATCHOK/smali/a/Catch.smali" <<'SMALI'
.class public La/CatchOk;
.super Ljava/lang/Object;
.method public static m(I)I
    .registers 2
    :start
    div-int v0, p0, p0
    :end
    return v0
    :handler
    const/4 v0, 0x0
    return v0
    .catch Ljava/lang/ArithmeticException; {:start .. :end} :handler
.end method
SMALI
{ timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$CATCHOK/smali" out_dex="$CATCHOK/out.dex" \
    >"$CATCHOK/out" 2>"$CATCHOK/err"; } 2>>"$CATCHOK/shell.err"
catchok_rc=$?
if [ "$catchok_rc" -eq 0 ] && dex_magic_ok "$CATCHOK/out.dex"; then
    ok "valid .catch still assembles"
else
    fail "valid .catch rejected (rc=$catchok_rc)"
fi

# ---------------------------------------------------------------------------
# 5b. Regression: compact numeric array initializer silently swallowed the
#     following methods.  `{ 0x1, 0x2 }` is the control; whitespace before
#     the closing brace must not change what gets assembled.
# ---------------------------------------------------------------------------
compact_case() { # <name> <array-value>
    local name="$1" val="$2"
    local d="$W/regress/$name"
    mkdir -p "$d/smali/a"
    cat > "$d/smali/a/B.smali" <<SMALI
.class public La/B;
.super Ljava/lang/Object;
.field public static final F:[I = $val
.method public static m()I
    .registers 1
    const/4 v0, 0x1
    return v0
.end method
SMALI
    timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$d/smali" out_dex="$d/out.dex" \
        >"$d/out" 2>"$d/err"
    echo $?
}

check_compact() { # <label> <name> <value>
    local label="$1" name="$2" val="$3"
    local rc d
    rc="$(compact_case "$name" "$val")"
    d="$W/regress/$name"
    if [ "$rc" -eq 124 ] || [ "$rc" -gt 128 ]; then
        fail "$label: crash/timeout (rc=$rc)"
        return
    fi
    if [ "$rc" -ne 0 ]; then
        fail "$label: rejected (rc=$rc), compact syntax must be accepted"
        return
    fi
    if ! dex_magic_ok "$d/out.dex"; then
        fail "$label: rc=0 but no valid DEX"
        return
    fi
    rm -rf "$d/dis"
    timeout -k 2 10 "$AGENTX" tool read_dex path="$d/out.dex" out_dir="$d/dis" \
        >"$d/dis.json" 2>"$d/dis.err"
    local nm
    nm="$(grep -rhc '^\.method ' "$d/dis" 2>/dev/null | awk '{s+=$1} END {print s+0}')"
    if [ "$nm" -eq 1 ]; then
        ok "$label: method preserved"
    else
        fail "$label: DEX has $nm method(s), expected 1 (members silently dropped)"
    fi
}

check_compact "compact array (spaced)"  compact-spaced  "{ 0x1, 0x2 }"
check_compact "compact array (no space)" compact-tight  "{0x1, 0x2}"

# Whitespace is not part of the encoding: both forms must produce the exact
# same DEX, not merely a DEX with the method present.
if cmp -s "$W/regress/compact-spaced/out.dex" "$W/regress/compact-tight/out.dex"; then
    ok "compact and spaced arrays produce byte-identical DEX"
else
    fail "compact and spaced arrays differ byte-wise"
fi

# The same compact-array bug affected annotation values, where the swallowed
# text used to include ".end annotation" and the following method.
ANNC="$W/regress/annot-compact"
mkdir -p "$ANNC/smali/a"
cat > "$ANNC/smali/a/B.smali" <<'SMALI'
.class public La/AnnCompact;
.super Ljava/lang/Object;
.annotation runtime La/Ann;
    value = {0x1,0x2}
.end annotation
.method public static m()I
    .registers 1
    const/4 v0, 0x1
    return v0
.end method
SMALI
{ timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$ANNC/smali" out_dex="$ANNC/out.dex" \
    >"$ANNC/out" 2>"$ANNC/err"; } 2>>"$ANNC/shell.err"
annc_rc=$?
if [ "$annc_rc" -eq 0 ] && dex_magic_ok "$ANNC/out.dex"; then
    rm -rf "$ANNC/dis"
    timeout -k 2 10 "$AGENTX" tool read_dex path="$ANNC/out.dex" out_dir="$ANNC/dis" \
        >"$ANNC/dis.json" 2>"$ANNC/dis.err"
    annc_methods="$(grep -rhc '^\.method ' "$ANNC/dis" 2>/dev/null | awk '{s+=$1} END {print s+0}')"
    if [ "$annc_methods" -eq 1 ]; then
        ok "compact annotation array keeps the method and annotation end"
    else
        fail "compact annotation array lost members ($annc_methods methods, expected 1)"
    fi
else
    fail "compact annotation array rejected (rc=$annc_rc)"
fi

# ---------------------------------------------------------------------------
# 5c. Regression: ~100k nested annotation-array values overflow the parser
#     stack (SIGSEGV).  A clean depth-limit rejection is acceptable.
# ---------------------------------------------------------------------------
DEEP="$W/regress/deep"
mkdir -p "$DEEP/smali/a"
python3 - "$DEEP/smali/a/B.smali" <<'PY'
import sys
depth = 100000
blob = (".class public La/Deep;\n.super Ljava/lang/Object;\n"
        ".annotation runtime La/Deep;\nvalue = " +
        "{" * depth + "0x1 " + "}" * depth +
        "\n.end annotation\n"
        ".method public static m()V\n    .registers 1\n    return-void\n.end method\n")
open(sys.argv[1], "w").write(blob)
PY
{ timeout -k 2 15 "$AGENTX" tool smali_assemble src_dir="$DEEP/smali" out_dex="$DEEP/out.dex" \
    >"$DEEP/out" 2>"$DEEP/err"; } 2>>"$DEEP/shell.err"
deep_rc=$?
if [ "$deep_rc" -eq 124 ] || [ "$deep_rc" -eq 137 ]; then
    fail "deep annotation (100k): timeout (rc=$deep_rc)"
elif [ "$deep_rc" -gt 128 ]; then
    fail "deep annotation (100k): signal $((deep_rc - 128)) (rc=$deep_rc)"
elif [ "$deep_rc" -eq 0 ]; then
    fail "deep annotation (100k): accepted (expected a depth-limit error)"
elif grep -qi 'error' "$DEEP/out" "$DEEP/err" 2>/dev/null; then
    ok "deep annotation (100k): cleanly rejected with a depth diagnostic (rc=$deep_rc)"
else
    fail "deep annotation (100k): rc=$deep_rc without a diagnostic"
fi

# Normal nesting (arrays and sub-annotations) must remain accepted.
NEST="$W/regress/nested"
mkdir -p "$NEST/smali/a"
cat > "$NEST/smali/a/B.smali" <<'SMALI'
.class public La/Nested;
.super Ljava/lang/Object;
.annotation runtime La/A;
    value = {{{{{0x1}}}}}
    sub = .subannotation La/S;
        x = .subannotation La/T;
            y = 0x2
        .end subannotation
    .end subannotation
.end annotation
.method public static m()V
    .registers 1
    return-void
.end method
SMALI
{ timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$NEST/smali" out_dex="$NEST/out.dex" \
    >"$NEST/out" 2>"$NEST/err"; } 2>>"$NEST/shell.err"
nest_rc=$?
if [ "$nest_rc" -eq 0 ] && dex_magic_ok "$NEST/out.dex"; then
    ok "normal nested annotation values still assemble"
else
    fail "normal nested annotation values rejected (rc=$nest_rc)"
fi

# ---------------------------------------------------------------------------
# 5d. Regression: a branch to an undefined label must be rejected.  It used
#     to assemble with rc=0 and encode the branch as +0 (a self-loop).
# ---------------------------------------------------------------------------
UNDEF="$W/regress/undef"
mkdir -p "$UNDEF/smali/a"
cat > "$UNDEF/smali/a/B.smali" <<'SMALI'
.class public La/Undef;
.super Ljava/lang/Object;
.method public static m(I)I
    .registers 2
    if-eqz p0, :missing
    const/4 v0, 0x1
    return v0
.end method
SMALI
timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$UNDEF/smali" out_dex="$UNDEF/out.dex" \
    >"$UNDEF/out" 2>"$UNDEF/err"
undef_rc=$?
if [ "$undef_rc" -eq 124 ] || [ "$undef_rc" -eq 137 ]; then
    fail "undefined label: timeout (rc=$undef_rc)"
elif [ "$undef_rc" -gt 128 ]; then
    fail "undefined label: signal $((undef_rc - 128)) (rc=$undef_rc)"
elif [ "$undef_rc" -eq 0 ]; then
    fail "undefined label: accepted (branch is encoded as +0, a silent self-loop)"
elif grep -qi 'error' "$UNDEF/out" "$UNDEF/err" 2>/dev/null; then
    ok "undefined label cleanly rejected (rc=$undef_rc)"
else
    fail "undefined label: rc=$undef_rc without a diagnostic"
fi

# Resolution must still accept defined forward and backward labels.
LABELS="$W/regress/labels"
mkdir -p "$LABELS/smali/a"
cat > "$LABELS/smali/a/B.smali" <<'SMALI'
.class public La/Labels;
.super Ljava/lang/Object;
.method public static m(I)I
    .registers 2
    :back
    if-eqz p0, :fwd
    const/4 v0, 0x1
    goto :end
    :fwd
    const/4 v0, 0x2
    :end
    return v0
.end method
SMALI
{ timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$LABELS/smali" out_dex="$LABELS/out.dex" \
    >"$LABELS/out" 2>"$LABELS/err"; } 2>>"$LABELS/shell.err"
labels_rc=$?
if [ "$labels_rc" -eq 0 ] && dex_magic_ok "$LABELS/out.dex"; then
    ok "valid forward/backward labels still assemble"
else
    fail "valid forward/backward labels rejected (rc=$labels_rc)"
fi

# A switch target that is never defined is the same unresolved-reference bug.
SWUNDEF="$W/regress/switch-undef"
mkdir -p "$SWUNDEF/smali/a"
cat > "$SWUNDEF/smali/a/B.smali" <<'SMALI'
.class public La/SwitchUndef;
.super Ljava/lang/Object;
.method public static m(I)V
    .registers 2
    packed-switch p0, :sw
    return-void
    :sw
    .packed-switch 0x0
        :missing
    .end packed-switch
.end method
SMALI
{ timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$SWUNDEF/smali" out_dex="$SWUNDEF/out.dex" \
    >"$SWUNDEF/out" 2>"$SWUNDEF/err"; } 2>>"$SWUNDEF/shell.err"
swundef_rc=$?
if [ "$swundef_rc" -eq 124 ] || [ "$swundef_rc" -gt 128 ]; then
    fail "undefined switch target: crash/timeout (rc=$swundef_rc)"
elif [ "$swundef_rc" -eq 0 ]; then
    fail "undefined switch target: accepted"
elif grep -qi 'error' "$SWUNDEF/out" "$SWUNDEF/err" 2>/dev/null; then
    ok "undefined switch target cleanly rejected (rc=$swundef_rc)"
else
    fail "undefined switch target: rc=$swundef_rc without a diagnostic"
fi

# A defined label that does not point at the switch payload must also fail;
# otherwise the encoder would compute the case offsets from the wrong base.
SWMIS="$W/regress/switch-mismatch"
mkdir -p "$SWMIS/smali/a"
cat > "$SWMIS/smali/a/B.smali" <<'SMALI'
.class public La/SwitchMismatch;
.super Ljava/lang/Object;
.method public static m(I)V
    .registers 2
    packed-switch p0, :notpayload
    return-void
    :notpayload
    nop
    :payload
    .packed-switch 0x0
        :notpayload
    .end packed-switch
.end method
SMALI
{ timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$SWMIS/smali" out_dex="$SWMIS/out.dex" \
    >"$SWMIS/out" 2>"$SWMIS/err"; } 2>>"$SWMIS/shell.err"
swmis_rc=$?
if [ "$swmis_rc" -eq 124 ] || [ "$swmis_rc" -gt 128 ]; then
    fail "switch payload mismatch: crash/timeout (rc=$swmis_rc)"
elif [ "$swmis_rc" -eq 0 ]; then
    fail "switch payload mismatch: accepted"
elif grep -qi 'error' "$SWMIS/out" "$SWMIS/err" 2>/dev/null; then
    ok "switch payload mismatch cleanly rejected (rc=$swmis_rc)"
else
    fail "switch payload mismatch: rc=$swmis_rc without a diagnostic"
fi

# The same label rules must keep a valid fill-array-data payload working.
ARRDATA="$W/regress/array-data"
mkdir -p "$ARRDATA/smali/a"
cat > "$ARRDATA/smali/a/B.smali" <<'SMALI'
.class public La/ArrayData;
.super Ljava/lang/Object;
.method public static m()[I
    .registers 2
    const/4 v0, 0x4
    new-array v0, v0, [I
    fill-array-data v0, :data
    return-object v0
    :data
    .array-data 4
        0x1
        0x2
        0x3
        0x4
    .end array-data
.end method
SMALI
{ timeout -k 2 10 "$AGENTX" tool smali_assemble src_dir="$ARRDATA/smali" out_dex="$ARRDATA/out.dex" \
    >"$ARRDATA/out" 2>"$ARRDATA/err"; } 2>>"$ARRDATA/shell.err"
arrdata_rc=$?
if [ "$arrdata_rc" -eq 0 ] && dex_magic_ok "$ARRDATA/out.dex"; then
    ok "valid fill-array-data label still assembles"
else
    fail "valid fill-array-data label rejected (rc=$arrdata_rc)"
fi

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
echo ""
printf '== summary: pass=%d fail=%d ==\n' "$PASS" "$FAIL"
printf '== measured: classes=%d methods=%d dex_bytes=%s wall=%ss maxrss=%sKiB (limit %dKiB) ==\n' \
    "$N" "$((N * 20))" "$DEX_SIZE" "$ELAPSED" "$RSS" "$RSS_LIMIT_KIB"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
