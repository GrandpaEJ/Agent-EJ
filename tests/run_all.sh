#!/usr/bin/env bash
# Resource-aware test runner for Agent EJ: discovers tests/test_*.sh and
# standalone tests/test_*.c, runs them from the repo root with EJ_TEST=1 and
# AGENT_EJ set, logs output, enforces a timeout and records wall time plus
# max RSS/CPU when GNU-compatible time(1) exists.  Never builds agent-ej/obj/.

set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LIB="$ROOT/tests/lib.sh"
if [ ! -r "$LIB" ]; then
    echo "error: missing $LIB" >&2
    exit 2
fi
# shellcheck source=tests/lib.sh
. "$LIB"
# shellcheck source=tests/sdk.sh
. "$ROOT/tests/sdk.sh"

# Tests may ship helper tool shims (for example baksmali from the smali jars
# bundled with the Android SDK).  They are ordinary scripts and still exit
# non-zero when the real tool cannot be found.
if [ -d "$ROOT/tests/bin" ]; then
    PATH="$ROOT/tests/bin:$PATH"
    export PATH
fi

INVOKE_CWD=$PWD
FILTER=""
FAST=0
TIMEOUT=600
FAIL_FAST=0
VERBOSE=0
JSON=""
METRICS=1
LIST=0
die() { printf 'error: %s\n' "$1" >&2; exit 2; }

while [ $# -gt 0 ]; do
    case $1 in
        --list) LIST=1 ;;
        --filter) [ $# -ge 2 ] || die "--filter needs a REGEX"; FILTER=$2; shift ;;
        --filter=*) FILTER=${1#*=} ;;
        --fast) FAST=1 ;;
        --timeout) [ $# -ge 2 ] || die "--timeout needs SEC"; TIMEOUT=$2; shift ;;
        --timeout=*) TIMEOUT=${1#*=} ;;
        --fail-fast) FAIL_FAST=1 ;;
        --verbose|-v) VERBOSE=1 ;;
        --json) [ $# -ge 2 ] && [ -n "$2" ] || die "--json needs PATH"; JSON=$2; shift ;;
        --json=*) JSON=${1#*=}; [ -n "$JSON" ] || die "--json needs PATH" ;;
        --no-metrics) METRICS=0 ;;
        -h|--help) ej_usage; exit 0 ;;
        *) die "unknown option '$1' (try --help)" ;;
    esac
    shift
done

case $TIMEOUT in
    ''|*[!0-9]*) die "--timeout must be a positive integer" ;;
esac
[ "$TIMEOUT" -gt 0 ] || die "--timeout must be a positive integer"

if [ -n "$FILTER" ]; then
    printf '' | grep -Eq -- "$FILTER" 2>/dev/null
    [ $? -eq 2 ] && die "invalid --filter regular expression: $FILTER"
fi

case $JSON in
    ''|/*) ;;
    *) JSON="$INVOKE_CWD/$JSON" ;;
esac

# Discovery directory: tests/ by default, or the internal self-test override.
ej_resolve_tests_dir "$ROOT" "$INVOKE_CWD" ||
    die "EJ_TESTS_DIR is not a directory: ${EJ_TESTS_DIR:-}"
cd "$ROOT" || die "cannot cd to $ROOT"

WORK=$(mktemp -d "${TMPDIR:-/tmp}/ej-tests.XXXXXX") || die "mktemp failed"
EJ_CHILD_PID=""
EJ_CHILD_PGID=""
cleanup() {
    ej_kill_child TERM
    rm -rf "$WORK"
}
on_signal() {
    trap - INT TERM HUP
    ej_kill_child TERM
    sleep 0.2 2>/dev/null || true
    ej_kill_child KILL
    EJ_CHILD_PID=""
    EJ_CHILD_PGID=""
    printf '\ninterrupted\n' >&2
    exit 130
}
trap cleanup EXIT
trap on_signal INT TERM HUP

# ---------------------------------------------------------------------------
# Discovery
# ---------------------------------------------------------------------------
ej_discover_tests "$TESTS_DIR" "$LABEL" "$FILTER" "$WORK/tests.tsv"
if [ "$LIST" = 1 ]; then
    ej_print_list "$WORK/tests.tsv"
    exit 0
fi

# ---------------------------------------------------------------------------
# Tools, metrics and timeout setup
# ---------------------------------------------------------------------------
ej_setup_timeout
ej_setup_metrics "$METRICS"
CC_CMD=${CC:-cc}
export EJ_TEST=1
export AGENT_EJ="$ROOT/agent-ej"

ej_environment_line "$TIME_CMD_FOUND" "$ROOT"
COUNT=$(wc -l < "$WORK/tests.tsv" | tr -d ' ')
printf 'running %s test(s) from %s (timeout %ss)\n' "$COUNT" "$LABEL" "$TIMEOUT"

# ---------------------------------------------------------------------------
# Execution
# ---------------------------------------------------------------------------
idx=0; total=0; pass=0; fail=0; skip=0; peak=0
: > "$WORK/objects"
start_all=$(ej_now_ns)

while IFS=$TAB read -r name kind path; do
    [ -n "$name" ] || continue
    idx=$((idx + 1))

    if [ "$FAST" = 1 ] && ej_is_heavy "$path"; then
        total=$((total + 1)); skip=$((skip + 1))
        printf 'skip %d - %s (heavy; --fast)\n' "$idx" "$name"
        printf '%s\n' "$(ej_json_object "$name" skip 0 0 'heavy (--fast)')" \
            >> "$WORK/objects"
        continue
    fi
    total=$((total + 1))

    log="$WORK/test.$idx.log"
    mfile="$WORK/test.$idx.metrics"
    : > "$mfile"
    EJ_RSS=0; EJ_CPU_U=0; EJ_CPU_S=0
    start=$(ej_now_ns)
    rc=0
    compile_failed=0
    detail=""
    status=pass

    if [ "$kind" = c ]; then
        bin="$WORK/test.$idx.bin"
        cmd=()
        [ -n "$TIMEOUT_BIN" ] && cmd+=("$TIMEOUT_BIN" "$TIMEOUT")
        # CC may contain flags ("cc -fsanitize=..."); split it deliberately.
        # shellcheck disable=SC2206
        cmd+=($CC_CMD -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
            -Isrc/android/smali -Isrc/android/arsc \
            -Ivendor/cJSON -Ivendor/linenoise "$path" -o "$bin")
        ej_run_logged "$WORK/test.$idx.compile" "" "" "${cmd[@]}"
        rc=$?
        if [ "$rc" -ne 0 ]; then
            compile_failed=1
            cp "$WORK/test.$idx.compile" "$log" 2>/dev/null || :
            if [ -n "$TIMEOUT_BIN" ] && ej_is_timeout_rc "$rc"; then
                detail="compile timeout after ${TIMEOUT}s"
            else
                detail="compile/link failed (exit $rc)"
            fi
        else
            cmd=()
            [ -n "$TIMEOUT_BIN" ] && cmd+=("$TIMEOUT_BIN" "$TIMEOUT")
            cmd+=("$bin")
            ej_run_logged "$WORK/test.$idx.run" "$mfile" "$METRICS_CMD" "${cmd[@]}"
            rc=$?
            cat "$WORK/test.$idx.compile" "$WORK/test.$idx.run" > "$log" 2>/dev/null || :
        fi
    else
        cmd=()
        [ -n "$TIMEOUT_BIN" ] && cmd+=("$TIMEOUT_BIN" "$TIMEOUT")
        cmd+=(bash "$path")
        ej_run_logged "$log" "$mfile" "$METRICS_CMD" "${cmd[@]}"
        rc=$?
    fi

    end=$(ej_now_ns)
    wall_ms=$(( (end - start) / 1000000 ))
    [ "$wall_ms" -lt 0 ] && wall_ms=0
    ej_read_metrics "$mfile"
    [ "$EJ_RSS" -gt "$peak" ] && peak=$EJ_RSS

    if [ "$compile_failed" = 1 ]; then
        status=fail
    elif [ -n "$TIMEOUT_BIN" ] && ej_is_timeout_rc "$rc"; then
        status=fail; detail="timeout after ${TIMEOUT}s"
    elif [ "$rc" -eq 77 ]; then
        status=skip; detail="exit 77"
    elif [ "$rc" -ne 0 ]; then
        status=fail; detail="exit $rc"
    else
        reason=$(ej_skip_reason "$log") && { status=skip; detail=$reason; }
    fi

    case $status in
        pass) pass=$((pass + 1)) ;;
        fail) fail=$((fail + 1)) ;;
        skip) skip=$((skip + 1)) ;;
    esac

    extra=""
    [ -n "$METRICS_CMD" ] &&
        extra=", rss ${EJ_RSS}KB, cpu ${EJ_CPU_U}+${EJ_CPU_S}s"
    case $status in
        pass)
            printf 'ok %d - %s (%s%s)\n' "$idx" "$name" "$(ej_fmt_ms "$wall_ms")" "$extra"
            ;;
        fail)
            printf 'not ok %d - %s (%s%s; %s)\n' \
                "$idx" "$name" "$(ej_fmt_ms "$wall_ms")" "$extra" "$detail"
            ;;
        skip)
            printf 'skip %d - %s (%s)\n' "$idx" "$name" "$detail"
            ;;
    esac

    rss_json=$EJ_RSS
    [ "$status" = skip ] && rss_json=0
    printf '%s\n' "$(ej_json_object "$name" "$status" "$wall_ms" "$rss_json" "$detail")" \
        >> "$WORK/objects"

    if [ "$status" = fail ]; then
        printf -- '--- output tail: %s (last 40 lines) ---\n' "$name"
        ej_tail40 "$log"
    elif [ "$VERBOSE" = 1 ] && [ -s "$log" ]; then
        printf -- '--- output: %s ---\n' "$name"
        cat "$log"
    fi

    if [ "$status" = fail ] && [ "$FAIL_FAST" = 1 ]; then
        printf 'fail-fast: stopping after %d test(s)\n' "$idx" >&2
        break
    fi
done < "$WORK/tests.tsv"

end_all=$(ej_now_ns)
wall_ms=$(( (end_all - start_all) / 1000000 ))
[ "$wall_ms" -lt 0 ] && wall_ms=0
known=0
[ -n "$METRICS_CMD" ] && known=1
ej_print_summary "$total" "$pass" "$fail" "$skip" "$wall_ms" "$peak" "$known"

json_rc=0
if [ -n "$JSON" ]; then
    if ! ej_write_json "$JSON" "$total" "$pass" "$fail" "$skip" \
            "$wall_ms" "$peak" "$WORK/objects"; then
        printf 'error: cannot write JSON summary to %s\n' "$JSON" >&2
        json_rc=1
    fi
fi

[ "$fail" -eq 0 ] && [ "$json_rc" -eq 0 ] && exit 0
exit 1
