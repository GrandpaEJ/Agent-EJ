#!/usr/bin/env bash
# Adversarial mutation fuzzer for the native Smali -> DEX assembler.
#
# It starts from a valid, feature-rich seed class, applies one seeded random
# mutation per iteration (line and byte level), assembles the result with a
# hard timeout, and classifies the outcome:
#
#   ok        rc == 0, DEX exists, magic is "dex\n" and no silent member loss
#   rejected  rc in 1..128 with a diagnostic (a clean rejection is a pass)
#   finding   timeout, signal, rc == 0 with no/bad DEX, nonzero exit without a
#             diagnostic, or rc == 0 while all declared methods disappeared
#
# Usage:
#   tests/fuzz_smali.sh [path-to-agent-ej]
#   ITERS=500 SEED=1 tests/fuzz_smali.sh
#
# Findings are preserved under /tmp/opencode/smalifuzz-work/fail-<n>/ together
# with the exact smali tree, stdout/stderr and metadata. Everything else lives
# in a per-run temp directory that is removed on exit.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
AGENTX="${1:-$ROOT/agent-ej}"
ITERS="${ITERS:-500}"
SEED="${SEED:-1}"
TIMEOUT="${TIMEOUT:-10}"
BASE="/tmp/opencode/smalifuzz-work"
WORK="$BASE/run.$$"

if [ ! -x "$AGENTX" ]; then
    echo "SKIP: $AGENTX is not executable"
    exit 0
fi
if ! command -v python3 >/dev/null 2>&1; then
    echo "SKIP: python3 is required for the mutation generator"
    exit 0
fi
case "$ITERS" in
    ''|*[!0-9]*) echo "FATAL: ITERS must be a positive integer (got '$ITERS')" >&2; exit 2 ;;
esac
[ "$ITERS" -gt 0 ] || { echo "FATAL: ITERS must be > 0" >&2; exit 2; }
ITERS=$((10#$ITERS))

mkdir -p "$BASE"
rm -rf "$BASE"/fail-*
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

PASS=0
REJECTED=0
FINDINGS=0
FAILN=0

# ---------------------------------------------------------------------------
# Seed: exercises class/fields/static values, constructor, registers,
# const-string, branches, packed switch, try/catch, invokes, array ops,
# annotations and debug directives (.line/.local/.param).
# ---------------------------------------------------------------------------
SEEDDIR="$WORK/seedcase"
mkdir -p "$SEEDDIR/smali/a"
cat > "$SEEDDIR/smali/a/B.smali" <<'SMALI'
.class public final La/B;
.super Ljava/lang/Object;
.source "B.java"

.annotation runtime Ljava/lang/Deprecated;
.end annotation

.field private name:Ljava/lang/String;
.field public static final TAG:Ljava/lang/String; = "Bseed"
.field public static counter:I = 0x2a
.field public static final NUMS:[I = { 0x1, 0x2, 0x3 }

.method public constructor <init>()V
    .registers 2
    .line 10
    .local v0, "s":Ljava/lang/String;
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    const-string v0, "hello"
    iput-object v0, p0, La/B;->name:Ljava/lang/String;
    return-void
.end method

.method public static compute(I)I
    .registers 4
    .param p0, "n"
    .line 20
    .local v0, "acc":I
    const/4 v0, 0x0
    if-lez p0, :cond_1
    add-int/lit8 v0, p0, 0x1
    :cond_1
    return v0
.end method

.method public static choose(I)Ljava/lang/String;
    .registers 3
    packed-switch p0, :pswitch_data_0
    const-string v0, "none"
    return-object v0
    :pswitch_0
    const-string v0, "zero"
    return-object v0
    :pswitch_1
    const-string v0, "one"
    return-object v0
    :pswitch_data_0
    .packed-switch 0x0
        :pswitch_0
        :pswitch_1
    .end packed-switch
.end method

.method public static tryCatch(I)I
    .registers 3
    :try_start_0
    invoke-static {p0}, La/B;->compute(I)I
    move-result v0
    :try_end_0
    .catch Ljava/lang/Exception; {:try_start_0 .. :try_end_0} :catch_0
    return v0
    :catch_0
    move-exception v1
    const/4 v0, -0x1
    return v0
.end method

.method public static arrays(I)[I
    .registers 5
    new-array v0, p0, [I
    const/4 v1, 0x0
    const/4 v2, 0x9
    aput v2, v0, v1
    aget v3, v0, v1
    array-length v4, v0
    return-object v0
.end method

.method public static useVirtual(Ljava/lang/String;)I
    .registers 2
    invoke-virtual {p0}, Ljava/lang/String;->length()I
    move-result v0
    invoke-static {v0}, La/B;->compute(I)I
    move-result v0
    return v0
.end method
SMALI

# Independent DEX reader: counts member definitions in class_data. Prints
# "METHODS <n>" (and "CLASSES <n>") or "ERR" when the file cannot be parsed.
cat > "$WORK/dexcount.py" <<'PY'
import struct, sys

def uleb(b, o):
    r = 0
    s = 0
    while True:
        if o >= len(b):
            raise ValueError("uleb eof")
        x = b[o]
        o += 1
        r |= (x & 0x7f) << s
        if not x & 0x80:
            return r, o
        s += 7
        if s > 35:
            raise ValueError("uleb too long")

def main(path):
    b = open(path, "rb").read()
    if len(b) < 112 or b[:4] != b"dex\n":
        print("ERR")
        return
    fsize = struct.unpack_from("<I", b, 32)[0]
    if fsize > len(b):
        print("ERR")
        return
    csz, coff = struct.unpack_from("<II", b, 96)
    if csz > 1000000 or coff + csz * 32 > len(b):
        print("ERR")
        return
    classes = 0
    methods = 0
    for i in range(csz):
        cd = struct.unpack_from("<IIIIIIII", b, coff + 32 * i)
        classes += 1
        data_off = cd[6]
        if data_off == 0:
            continue
        if data_off >= len(b):
            print("ERR")
            return
        o = data_off
        sf, o = uleb(b, o)
        inf, o = uleb(b, o)
        dm, o = uleb(b, o)
        vm, o = uleb(b, o)
        methods += dm + vm
    print("CLASSES %d METHODS %d" % (classes, methods))

try:
    main(sys.argv[1])
except Exception:
    print("ERR")
PY

# ---------------------------------------------------------------------------
# Mutation generator. Deterministic for a given (SEED, iteration) pair.
# Prints a one-line description of the applied mutation.
# ---------------------------------------------------------------------------
cat > "$WORK/mutate.py" <<'PY'
import random, re, sys

src, dst, seed, it = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
rng = random.Random(seed * 100003 + it)
raw = open(src, "rb").read()
data = bytearray(raw)

def lines_of(buf):
    return buf.split(b"\n")

def join(lines):
    return b"\n".join(lines)

def choose_line(lines):
    return rng.randrange(len(lines))

def insert_after(anchor, blob):
    idx = data.find(anchor)
    if idx < 0:
        return False
    idx += len(anchor)
    data[idx:idx] = blob
    return True

def first_match(pattern):
    return re.search(pattern, bytes(data))

ops = [
    "delete-line", "duplicate-line", "opcode", "register", "string",
    "truncate", "nul", "bad-utf8", "huge-number", "braces", "labels",
    "long-name", "deep-annotation", "byte-flip",
]
op = rng.choices(ops, weights=[8, 8, 10, 8, 8, 8, 5, 5, 6, 8, 8, 6, 6, 6])[0]
desc = op

if op == "delete-line":
    ls = lines_of(bytes(data))
    i = choose_line(ls)
    desc = "delete-line %d" % (i + 1)
    del ls[i]
    data = bytearray(join(ls))

elif op == "duplicate-line":
    ls = lines_of(bytes(data))
    i = choose_line(ls)
    desc = "duplicate-line %d" % (i + 1)
    ls.insert(i, ls[i])
    data = bytearray(join(ls))

elif op == "opcode":
    pool = [
        b"nop", b"return-void", b"return", b"goto", b"const-string",
        b"invoke-static", b"invoke-virtual", b"move", b"move/from16",
        b"frobnicate", b"const-wide", b"if-eqz", b"aget-object",
        b"packed-switch", b"filled-new-array", b"throw",
    ]
    found = list(re.finditer(rb"(?<![A-Za-z0-9_$/.-])([a-z][a-z0-9/.-]{1,30})(?![A-Za-z0-9_$/.-])", bytes(data)))
    if found:
        m = rng.choice(found)
        repl = rng.choice(pool)
        data[m.start(1):m.end(1)] = repl
        desc = "opcode %s -> %s" % (m.group(1).decode("latin1"), repl.decode("latin1"))

elif op == "register":
    found = list(re.finditer(rb"(?<![A-Za-z0-9_$])([vp])([0-9]{1,10})(?![A-Za-z0-9_])", bytes(data)))
    if found:
        m = rng.choice(found)
        repl = rng.choice([b"v16", b"v255", b"v256", b"v65535", b"v65536",
                           b"v99999", b"v4294967295", b"p65536", b"p999999999"])
        data[m.start(0):m.end(0)] = repl
        desc = "register %s -> %s" % (m.group(0).decode("latin1"), repl.decode("latin1"))

elif op == "string":
    found = list(re.finditer(rb'"(?:\\.|[^"\\])*"', bytes(data)))
    if found:
        m = rng.choice(found)
        repl = rng.choice([
            b'"mutated"', b'"a\\"b"', b'"\\u00ff"', b'"' + b"Z" * 300 + b'"',
            b'"', b'"unterminated', b'"\xff\xfe"', b'"\\u12"', b'"{}[]"',
        ])
        data[m.start(0):m.end(0)] = repl
        desc = "string literal -> %d bytes" % len(repl)

elif op == "truncate":
    cut = rng.randrange(len(data) + 1)
    data = data[:cut]
    desc = "truncate at %d/%d" % (cut, len(raw))

elif op == "nul":
    pos = rng.randrange(len(data) + 1)
    data[pos:pos] = b"\x00"
    desc = "insert NUL at %d" % pos

elif op == "bad-utf8":
    pos = rng.randrange(len(data) + 1)
    blob = rng.choice([b"\xff\xfe", b"\x80\x80\x80", b"\xc3\x28", b"\xed\xa0\x80", b"\xf5\x80"])
    data[pos:pos] = blob
    desc = "insert invalid UTF-8 at %d" % pos

elif op == "huge-number":
    blob = rng.choice([b"999999999999999999999999999999",
                       b"-999999999999999999999999999999",
                       b"0xFFFFFFFFFFFFFFFFFFFFFFFF",
                       b"4294967296"])
    pos = rng.randrange(len(data) + 1)
    data[pos:pos] = b" " + blob + b" "
    desc = "insert huge number at %d" % pos

elif op == "braces":
    if rng.random() < 0.5:
        pos = rng.randrange(len(data) + 1)
        data[pos:pos] = b"{"
        desc = "insert '{' at %d" % pos
    else:
        hits = [m.start() for m in re.finditer(rb"}", bytes(data))]
        if hits:
            pos = rng.choice(hits)
            del data[pos]
            desc = "delete '}' at %d" % pos
        else:
            pos = rng.randrange(len(data) + 1)
            data[pos:pos] = b"}"
            desc = "insert '}' at %d" % pos

elif op == "labels":
    ls = lines_of(bytes(data))
    labels = [i for i, l in enumerate(ls) if l.strip().startswith(b":")]
    ends = [i for i, l in enumerate(ls) if b".end method" in l or b".end annotation" in l]
    kind = rng.choice(["duplicate", "delete-label", "delete-end"])
    if kind == "duplicate" and labels:
        i = rng.choice(labels)
        ls.insert(i, ls[i])
        desc = "duplicate label line %d" % (i + 1)
    elif kind == "delete-label" and labels:
        i = rng.choice(labels)
        desc = "delete label line %d" % (i + 1)
        del ls[i]
    elif ends:
        i = rng.choice(ends)
        desc = "delete terminator line %d" % (i + 1)
        del ls[i]
    else:
        i = choose_line(ls)
        ls.insert(i, b":dup_label")
        desc = "insert duplicate label at line %d" % (i + 1)
    data = bytearray(join(ls))

elif op == "long-name":
    name = b"L" + b"o" * 300
    for needle in (b"compute", b"counter", b"TAG"):
        idx = data.find(needle)
        if idx >= 0:
            data[idx:idx + len(needle)] = name
            desc = "300-char name replacing %s" % needle.decode()
            break
    else:
        desc = "long-name (no target)"

elif op == "deep-annotation":
    # 50% plausible depth, 50% beyond the observed stack limit (~86k).
    if rng.random() < 0.5:
        depth = rng.randint(1000, 50000)
    else:
        depth = rng.randint(80000, 160000)
    blob = (b".annotation runtime La/Deep;\nvalue = " + b"{" * depth +
            b"0x1 " + b"}" * depth + b"\n.end annotation\n")
    if not insert_after(b".super Ljava/lang/Object;\n", blob):
        data[0:0] = blob
    desc = "deep-annotation depth=%d" % depth

elif op == "byte-flip":
    if data:
        pos = rng.randrange(len(data))
        data[pos] ^= rng.randrange(1, 256)
        desc = "byte-flip at %d" % pos

open(dst, "wb").write(bytes(data))
print(desc)
PY

# Classify one case. Sets CASE_RC / CASE_REASON via globals.
run_case() {
    local cdir="$1"
    local mutation="${2:-}"
    local dex="$cdir/out.dex"
    local rc
    { timeout -k 2 "${TIMEOUT}s" "$AGENTX" tool \
        smali_assemble src_dir="$cdir/smali" out_dex="$dex" \
        >"$cdir/run.out" 2>"$cdir/run.err"; } 2>>"$cdir/shell.err"
    rc=$?
    CASE_RC=$rc
    CASE_REASON=""
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
        CASE_REASON="timeout after ${TIMEOUT}s (rc=$rc)"
        return 0
    fi
    if [ "$rc" -gt 128 ]; then
        CASE_REASON="killed by signal $((rc - 128)) (rc=$rc)"
        return 0
    fi
    if [ "$rc" -eq 0 ]; then
        if [ ! -s "$dex" ]; then
            CASE_REASON="rc=0 but no output DEX"
            return 0
        fi
        local magic
        magic="$(od -An -tx1 -N4 "$dex" 2>/dev/null | tr -d ' \n')"
        if [ "$magic" != "6465780a" ]; then
            CASE_REASON="rc=0 but DEX magic is '$magic' (expected 6465780a)"
            return 0
        fi
        # Silent corruption guard: smali that declares methods must not
        # produce a class with zero member definitions. Skip truncation/NUL
        # cases: there the mutation itself removed the rest of the file.
        local nmethods skip_shape=0
        case "$mutation" in
            *NUL*|truncate*) skip_shape=1 ;;
        esac
        nmethods="$(grep -c '^[[:space:]]*\.method[[:space:]]' "$cdir/smali/a/B.smali" 2>/dev/null || true)"
        [ -n "$nmethods" ] || nmethods=0
        if [ "$skip_shape" -eq 0 ] && [ "$nmethods" -gt 0 ]; then
            local shape
            shape="$(python3 "$WORK/dexcount.py" "$dex")"
            case "$shape" in
                "CLASSES "*" METHODS 0")
                    CASE_REASON="rc=0 but DEX has 0 method definitions while source declares $nmethods"
                    return 0 ;;
            esac
        fi
        return 0
    fi
    # Nonzero, not a signal, not a timeout: must explain itself.
    if grep -q '"error"' "$cdir/run.out" 2>/dev/null; then
        return 0
    fi
    if grep -qi 'error' "$cdir/run.err" 2>/dev/null; then
        return 0
    fi
    CASE_REASON="rc=$rc with no diagnostic"
    return 0
}

record_finding() {
    local cdir="$1" iteration="$2" mutation="$3"
    FAILN=$((FAILN + 1))
    FINDINGS=$((FINDINGS + 1))
    local fdir="$BASE/fail-$FAILN"
    rm -rf "$fdir"
    mkdir -p "$fdir"
    cp -a "$cdir/smali" "$fdir/"
    cp -f "$cdir/run.out" "$cdir/run.err" "$fdir/" 2>/dev/null || true
    [ -f "$cdir/shell.err" ] && cp -f "$cdir/shell.err" "$fdir/"
    cat > "$fdir/meta.txt" <<META
iteration=$iteration
mutation=$mutation
rc=$CASE_RC
reason=$CASE_REASON
agent=$AGENTX
seed=$SEED
META
    printf 'FINDING %d [%s] iter=%d mutation=%s -> %s\n' \
        "$FAILN" "$CASE_REASON" "$iteration" "$mutation" "$fdir"
}

# ---------------------------------------------------------------------------
# Seed sanity: it must assemble, otherwise the fuzzer has nothing to mutate.
# ---------------------------------------------------------------------------
echo "== smali assembler fuzz =="
echo "  agent:   $AGENTX"
if command -v sha256sum >/dev/null 2>&1; then
    echo "  sha256:  $(sha256sum "$AGENTX" | cut -c1-16)"
fi
echo "  iters:   $ITERS   seed: $SEED   timeout: ${TIMEOUT}s"
echo "  workdir: $BASE"

run_case "$SEEDDIR" seed
if [ -n "$CASE_REASON" ]; then
    echo "FATAL: seed sanity check failed: $CASE_REASON"
    cat "$SEEDDIR/run.out" "$SEEDDIR/run.err"
    exit 1
fi
if [ "$CASE_RC" -ne 0 ] || [ ! -s "$SEEDDIR/out.dex" ]; then
    echo "FATAL: seed did not assemble (rc=$CASE_RC):"
    cat "$SEEDDIR/run.out" "$SEEDDIR/run.err"
    exit 1
fi
seed_magic="$(od -An -tx1 -N4 "$SEEDDIR/out.dex" | tr -d ' \n')"
if [ "$seed_magic" != "6465780a" ]; then
    echo "FATAL: seed output is not a DEX (magic '$seed_magic')"
    exit 1
fi
seed_shape="$(python3 "$WORK/dexcount.py" "$SEEDDIR/out.dex")"
if [ "$seed_shape" != "CLASSES 1 METHODS 6" ]; then
    echo "FATAL: seed DEX lost members ($seed_shape, expected CLASSES 1 METHODS 6)"
    exit 1
fi
echo "  seed:    $(grep -c '^\.method ' "$SEEDDIR/smali/a/B.smali") methods, $(wc -c < "$SEEDDIR/out.dex") byte DEX"

# ---------------------------------------------------------------------------
# Mutation loop
# ---------------------------------------------------------------------------
CASE="$WORK/case"
for i in $(seq 1 "$ITERS"); do
    rm -rf "$CASE"
    mkdir -p "$CASE/smali/a"
    if ! mutation="$(python3 "$WORK/mutate.py" "$SEEDDIR/smali/a/B.smali" \
                      "$CASE/smali/a/B.smali" "$SEED" "$i")"; then
        echo "FATAL: mutation generator failed at iteration $i"
        exit 1
    fi
    run_case "$CASE" "$mutation"
    if [ -n "$CASE_REASON" ]; then
        record_finding "$CASE" "$i" "$mutation"
    elif [ "$CASE_RC" -eq 0 ]; then
        PASS=$((PASS + 1))
    else
        REJECTED=$((REJECTED + 1))
    fi
    if [ $((i % 100)) -eq 0 ]; then
        printf '  ... %d/%d (ok=%d rejected=%d findings=%d)\n' \
            "$i" "$ITERS" "$PASS" "$REJECTED" "$FINDINGS"
    fi
done

echo ""
if [ "$FAILN" -gt 0 ]; then
    echo "findings kept in $BASE/fail-1 .. fail-$FAILN"
fi
printf 'cases=%d ok=%d rejected=%d findings=%d\n' \
    "$ITERS" "$PASS" "$REJECTED" "$FINDINGS"
[ "$FINDINGS" -eq 0 ] || exit 1
exit 0
