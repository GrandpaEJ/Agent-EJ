#!/usr/bin/env bash
# Self-test for tests/run_all.sh.  Builds a throwaway tests directory with
# synthetic passing, failing, skipping and heavy tests and drives the runner
# through its discovery/filter/JSON/metrics paths.  No repo files are touched
# (except this script's own temp dir under $TMPDIR) and no compiler is needed
# unless one is available for the C-only discovery check.
#
# Run: ./tests/test_harness_self.sh

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUN="$ROOT/tests/run_all.sh"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/ej-harness-self.XXXXXX") || exit 1
D="$WORK/tests"
mkdir -p "$D"
export EJ_TESTS_DIR="$D"
trap 'rm -rf "$WORK"' EXIT

CHECK=0
FAILED=0
ok()  { CHECK=$((CHECK + 1)); printf 'ok %d - %s\n' "$CHECK" "$1"; }
bad() { CHECK=$((CHECK + 1)); FAILED=$((FAILED + 1)); printf 'not ok %d - %s\n' "$CHECK" "$1"; }
skipcheck() { CHECK=$((CHECK + 1)); printf 'skip %d - %s\n' "$CHECK" "$1"; }

check_status() { # status description
    if [ "$1" -eq 0 ]; then ok "$2"; else bad "$2"; fi
}
check_grep() { # ERE file description
    if grep -qE -- "$1" "$2" 2>/dev/null; then ok "$3"; else bad "$3"; fi
}
check_count() { # expected ERE file description
    local n
    n=$(grep -oE -- "$2" "$3" 2>/dev/null | wc -l | tr -d ' ')
    if [ "$n" -eq "$1" ]; then
        ok "$4"
    else
        bad "$4 (got $n, want $1)"
    fi
}

# ---------------------------------------------------------------------------
# Synthetic suite
# ---------------------------------------------------------------------------
cat > "$D/test_syn_pass.sh" <<'EOF'
#!/usr/bin/env bash
[ "${EJ_TEST:-}" = 1 ] || { echo "EJ_TEST is not 1" >&2; exit 5; }
[ -n "${AGENT_EJ:-}" ] || { echo "AGENT_EJ is not set" >&2; exit 5; }
[ "$AGENT_EJ" = "$PWD/agent-ej" ] || { echo "AGENT_EJ=$AGENT_EJ cwd=$PWD" >&2; exit 5; }
[ -f AGENTS.md ] || { echo "not running from repo root: $PWD" >&2; exit 6; }
echo "synthetic pass"
exit 0
EOF

cat > "$D/test_syn_fail.sh" <<'EOF'
#!/usr/bin/env bash
echo "synthetic failure" >&2
exit 3
EOF

cat > "$D/test_syn_skip.sh" <<'EOF'
#!/usr/bin/env bash
echo "not applicable"
exit 77
EOF

cat > "$D/test_syn_skipmarker.sh" <<'EOF'
#!/usr/bin/env bash
echo "skip: synthetic marker"
exit 0
EOF

cat > "$D/test_syn_heavy.sh" <<'EOF'
#!/usr/bin/env bash
# HEAVY: synthetic heavy test
echo "heavy"
exit 0
EOF

cat > "$D/test_syn_shadow.sh" <<'EOF'
#!/usr/bin/env bash
echo "shadow script owns the C file"
exit 0
EOF
cat > "$D/test_syn_shadow.c" <<'EOF'
#error "test_syn_shadow.c must never be compiled directly"
int main(void) { return 1; }
EOF
chmod +x "$D"/*.sh

# A standalone C test is compiled and run directly by the harness.  Only add
# it when the compiler named by CC exists, so the self-test works on hosts
# that use tests for shell-only modules.
CC_FIRST=${CC:-cc}; CC_FIRST=${CC_FIRST%% *}
HAVE_CC=0
if command -v "$CC_FIRST" >/dev/null 2>&1; then
    HAVE_CC=1
    cat > "$D/test_syn_cpass.c" <<'EOF'
#include <stdio.h>
int main(void) { puts("synthetic c pass"); return 0; }
EOF
fi

EXPECT_TOTAL=6 EXPECT_PASS=2
if [ "$HAVE_CC" = 1 ]; then
    EXPECT_TOTAL=7 EXPECT_PASS=3
fi

# Any ambient heavy tag would turn --fast into "skip everything".
unset EJ_HEAVY

# ---------------------------------------------------------------------------
# --list
# ---------------------------------------------------------------------------
LIST_OUT=$("$RUN" --list 2>"$WORK/list.err")
check_status $? "--list exits 0"

for name in test_syn_pass.sh test_syn_fail.sh test_syn_skip.sh \
            test_syn_skipmarker.sh test_syn_heavy.sh test_syn_shadow.sh; do
    case $LIST_OUT in
        *"$D/$name"*) ok "--list finds $name" ;;
        *) bad "--list misses $name" ;;
    esac
done
case $LIST_OUT in
    *"test_syn_heavy.sh (heavy)"*) ok "--list tags the heavy test" ;;
    *) bad "--list does not tag the heavy test" ;;
esac
case $LIST_OUT in
    *test_syn_shadow.c*) bad "--list includes a .c shadowed by a .sh" ;;
    *) ok "--list omits the shadowed .c" ;;
esac
if [ "$HAVE_CC" = 1 ]; then
    case $LIST_OUT in
        *"test_syn_cpass.c"*) ok "--list finds the standalone C test" ;;
        *) bad "--list misses the standalone C test" ;;
    esac
fi

# ---------------------------------------------------------------------------
# Full run: failures are nonzero, skips are not failures, JSON is complete
# ---------------------------------------------------------------------------
JSON1="$WORK/full.json"
"$RUN" --fast --filter 'test_syn_' --json "$JSON1" >"$WORK/full.log" 2>&1
RC=$?
if [ "$RC" -ne 0 ]; then
    ok "a failing test makes the runner exit nonzero"
else
    bad "a failing test still exited 0"
fi

if [ -f "$JSON1" ]; then
    check_grep '"total":'"$EXPECT_TOTAL"',' "$JSON1" \
        "JSON total is $EXPECT_TOTAL"
    check_grep '"pass":'"$EXPECT_PASS"',' "$JSON1" \
        "JSON pass count is $EXPECT_PASS"
    check_grep '"fail":1,' "$JSON1" "JSON fail count is 1"
    check_grep '"skip":3,' "$JSON1" "JSON skip count is 3"
    check_grep '"wall_s":[0-9]+\.[0-9]{3},' "$JSON1" \
        "JSON wall_s is a number"
    check_grep '"peak_rss_kb":[0-9]+,' "$JSON1" \
        "JSON peak_rss_kb is a number"
    check_grep '"name":"[^"]*test_syn_fail.sh","status":"fail"' "$JSON1" \
        "the failing test is reported fail"
    check_grep '"detail":"exit 3"' "$JSON1" \
        "the failing test detail records exit 3"
    check_grep '"detail":"skip: synthetic marker"' "$JSON1" \
        "the skip: marker is reported as skip"
    check_grep '"detail":"exit 77"' "$JSON1" \
        "exit 77 is reported as skip"
    check_grep '"status":"skip".*"detail":"heavy \(--fast\)"' "$JSON1" \
        "--fast skips the heavy test"
    check_grep '"status":"pass".*"detail":""' "$JSON1" \
        "at least one passing test has an empty detail"
    check_count "$EXPECT_PASS" '"status":"pass"' "$JSON1" \
        "JSON has $EXPECT_PASS pass objects"
    check_count 1 '"status":"fail"' "$JSON1" "JSON has 1 fail object"
    check_count 3 '"status":"skip"' "$JSON1" "JSON has 3 skip objects"
    if command -v python3 >/dev/null 2>&1; then
        if python3 -c 'import json,sys; json.load(open(sys.argv[1]))' "$JSON1" \
                2>/dev/null; then
            ok "JSON parses with python3 json"
        else
            bad "JSON does not parse"
        fi
    else
        skipcheck "python3 unavailable; JSON parse check skipped"
    fi
else
    bad "runner did not write the JSON summary"
fi

# The pass script itself enforced EJ_TEST, AGENT_EJ and cwd; make sure it ran.
if grep -q 'ok [0-9]* - .*test_syn_pass.sh' "$WORK/full.log"; then
    ok "the passing test ran with the documented environment"
else
    bad "the passing test did not run/report ok"
fi
if grep -q 'test_syn_shadow.c must never be compiled' "$WORK/full.log"; then
    bad "the shadowed C file was compiled"
else
    ok "the shadowed C file was not compiled"
fi

# ---------------------------------------------------------------------------
# Second run: only pass/skip tests, --no-metrics, exit 0
# ---------------------------------------------------------------------------
JSON2="$WORK/ok.json"
"$RUN" --fast --no-metrics --filter 'test_syn_(pass|skip)' --json "$JSON2" \
    >"$WORK/ok.log" 2>&1
RC=$?
if [ "$RC" -eq 0 ]; then
    ok "passing/skipping subset exits 0"
else
    bad "passing/skipping subset exited $RC"
fi
if [ -f "$JSON2" ]; then
    check_grep '"total":3,' "$JSON2" "filtered JSON total is 3"
    check_grep '"pass":1,' "$JSON2" "filtered JSON pass is 1"
    check_grep '"fail":0,' "$JSON2" "filtered JSON fail is 0"
    check_grep '"skip":2,' "$JSON2" "filtered JSON skip is 2"
    check_grep '"peak_rss_kb":0,' "$JSON2" \
        "--no-metrics suppresses peak RSS"
    check_grep '"name":"[^"]*test_syn_pass.sh","status":"pass","wall_ms":[0-9]*,"rss_kb":0,' \
        "$JSON2" "--no-metrics leaves per-test rss_kb at 0"
fi

# ---------------------------------------------------------------------------
# Timeout enforcement (only when timeout(1) exists)
# ---------------------------------------------------------------------------
if command -v timeout >/dev/null 2>&1; then
    cat > "$D/test_syn_slow.sh" <<'EOF'
#!/usr/bin/env bash
sleep 5
exit 0
EOF
    JSON3="$WORK/slow.json"
    "$RUN" --filter 'test_syn_slow' --timeout 1 --json "$JSON3" \
        >"$WORK/slow.log" 2>&1
    RC=$?
    if [ "$RC" -ne 0 ]; then
        ok "a test exceeding --timeout fails"
    else
        bad "a timed-out test exited 0"
    fi
    if [ -f "$JSON3" ]; then
        check_grep '"status":"fail".*"detail":"timeout after 1s"' "$JSON3" \
            "the timeout detail names the limit"
    fi
else
    skipcheck "timeout(1) unavailable; timeout self-check skipped"
fi

printf '\nharness self-test: %d checks, %d failed\n' "$CHECK" "$FAILED"
[ "$FAILED" -eq 0 ] || exit 1
exit 0
