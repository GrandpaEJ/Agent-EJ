#!/usr/bin/env bash
# Guardrail for benchmark/metrics_native.py: the quick suite must pass every
# per-case RSS/wall/CPU budget and emit valid JSON; an impossible budget must
# make the same run fail.  Uses the existing agent-ej binary (never builds).
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="${AGENT_EJ:-$ROOT/agent-ej}"
PY="${PYTHON:-python3}"
BENCH="$ROOT/benchmark/metrics_native.py"

if [ ! -x "$BIN" ]; then
    echo "skip: agent-ej not built ($BIN)"
    exit 77
fi
if ! command -v "$PY" >/dev/null 2>&1; then
    echo "skip: python3 not found"
    exit 77
fi
if [ ! -r "$BENCH" ]; then
    echo "FAIL: missing $BENCH"
    exit 1
fi

BASE=/tmp/opencode
mkdir -p "$BASE" 2>/dev/null || BASE=${TMPDIR:-/tmp}
WORK=$(mktemp -d "$BASE/ej-rss-budget.XXXXXX") || {
    echo "FAIL: mktemp failed"
    exit 1
}
trap 'rm -rf "$WORK"' EXIT INT TERM HUP

TIMEOUT=""
if command -v timeout >/dev/null 2>&1; then
    TIMEOUT=$(command -v timeout)
fi

run_bounded() { # seconds out-log command...
    local secs=$1 log=$2
    shift 2
    if [ -n "$TIMEOUT" ]; then
        "$TIMEOUT" "$secs" "$@" >"$log" 2>&1
    else
        "$@" >"$log" 2>&1
    fi
}

fail() {
    echo "FAIL: $*"
    if [ -n "${LOG:-}" ] && [ -s "$LOG" ]; then
        tail -n 40 "$LOG"
    fi
    exit 1
}

START=$(date +%s 2>/dev/null || echo 0)

# ---------------------------------------------------------------------------
# 1. Quick suite must pass and produce a complete, valid report.
# ---------------------------------------------------------------------------
LOG="$WORK/quick.log"
run_bounded 90 "$LOG" "$PY" "$BENCH" --suite quick --binary "$BIN" \
    --json "$WORK/quick.json"
rc=$?
if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
    fail "quick suite exceeded its 90s bound"
fi
if [ "$rc" -ne 0 ]; then
    fail "quick suite exited $rc (a budget or JSON check failed)"
fi
if [ ! -s "$WORK/quick.json" ]; then
    fail "quick suite did not write $WORK/quick.json"
fi

"$PY" - "$WORK/quick.json" <<'PY'
import json
import sys

path = sys.argv[1]
try:
    with open(path, "r", encoding="utf-8") as fh:
        doc = json.load(fh)
except (OSError, ValueError) as exc:
    print("FAIL: report is not valid JSON: %s" % exc)
    sys.exit(1)

expected = {
    "sysinfo", "elf_info", "elf_symbols", "elf_strings",
    "zip_create_quick", "zip_list_quick", "zip_test_quick",
    "zip_extract_quick", "smali_assemble_quick", "dex_stats_quick",
    "dex_refs_find_quick", "dex_diff_quick",
    "hash_file", "disk_usage", "find_duplicates", "batch_rename",
    "proc_list", "term_exec", "archive_create", "archive_list",
}
cases = doc.get("cases")
if not isinstance(cases, list) or not cases:
    print("FAIL: report has no cases array")
    sys.exit(1)
names = {c.get("case") for c in cases if isinstance(c, dict)}
missing = sorted(expected - names)
if missing:
    print("FAIL: missing expected cases: %s" % ", ".join(missing))
    sys.exit(1)
bad = [c for c in cases
       if not isinstance(c, dict) or c.get("result") != "pass"]
if bad:
    for c in bad:
        print("FAIL: %s -> %s (%s)" %
              (c.get("case"), c.get("result"), "; ".join(c.get("reasons", []))))
    sys.exit(1)
totals = doc.get("totals") or {}
if totals.get("fail", 0) != 0:
    print("FAIL: totals.fail=%s" % totals.get("fail"))
    sys.exit(1)
print("quick suite: %d cases, all pass" % len(cases))
PY
if [ $? -ne 0 ]; then
    fail "quick report validation failed"
fi

# ---------------------------------------------------------------------------
# 2. A deliberately impossible budget must make the suite exit non-zero.
# ---------------------------------------------------------------------------
cat > "$WORK/impossible.json" <<'JSON'
{"cases": {"sysinfo": {"max_rss_kb": 1}}}
JSON
LOG="$WORK/impossible.log"
run_bounded 20 "$LOG" "$PY" "$BENCH" --suite quick --binary "$BIN" \
    --thresholds "$WORK/impossible.json" --json "$WORK/impossible-out.json"
rc=$?
if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
    fail "impossible-budget run exceeded its 20s bound"
fi
if [ "$rc" -eq 0 ]; then
    fail "impossible max_rss_kb=1 budget did NOT fail (guard broken)"
fi
if [ -s "$WORK/impossible-out.json" ]; then
    "$PY" - "$WORK/impossible-out.json" <<'PY'
import json
import sys
try:
    with open(sys.argv[1], "r", encoding="utf-8") as fh:
        doc = json.load(fh)
except (OSError, ValueError):
    sys.exit(0)  # non-zero exit already proves the guard fired
for case in doc.get("cases", []):
    if case.get("case") == "sysinfo" and case.get("result") != "fail":
        print("FAIL: sysinfo passed an impossible max_rss_kb=1 budget")
        sys.exit(1)
sys.exit(0)
PY
    if [ $? -ne 0 ]; then
        fail "impossible-budget report did not mark sysinfo failed"
    fi
fi

END=$(date +%s 2>/dev/null || echo 0)
if [ "$START" -gt 0 ] && [ "$END" -ge "$START" ]; then
    ELAPSED=$((END - START))
else
    ELAPSED="?"
fi
if [ "$ELAPSED" != "?" ] && [ "$ELAPSED" -ge 120 ]; then
    fail "test runtime ${ELAPSED}s exceeded the 120s bound"
fi

echo "ok: quick budgets pass; impossible max_rss_kb=1 rejected (${ELAPSED}s)"
exit 0
