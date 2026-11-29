#!/usr/bin/env bash
# tests/lib.sh - helpers shared by tests/run_all.sh and
# tests/test_harness_self.sh.  This file is sourced, never executed.
#
# Bash 3.2 friendly (macOS): no associative arrays, no mapfile, no ${x,,}.
# Only bash + POSIX utilities + timeout(1) are required.

# ---------------------------------------------------------------------------
# JSON
# ---------------------------------------------------------------------------

# Escape one string for a JSON double-quoted value.
ej_json_escape() {
    local s=${1-}
    s=${s//\\/\\\\}
    s=${s//\"/\\\"}
    s=${s//$'\n'/\\n}
    s=${s//$'\r'/\\r}
    s=${s//$'\t'/\\t}
    # Remaining control bytes would make the JSON invalid; space is safe.
    s=${s//[[:cntrl:]]/ }
    printf '%s' "$s"
}

# Print one test object; the caller adds commas/newlines.
ej_json_object() { # name status wall_ms rss_kb detail
    printf '{"name":"%s","status":"%s","wall_ms":%d,"rss_kb":%d,"detail":"%s"}' \
        "$(ej_json_escape "$1")" "$2" "$3" "$4" "$(ej_json_escape "$5")"
}

# ---------------------------------------------------------------------------
# Time and metrics
# ---------------------------------------------------------------------------

# Wall-clock nanoseconds.  GNU date gives real ns; otherwise fall back to
# bash's SECONDS (1 s resolution) as required for BSD/macOS.
ej_now_ns() {
    local t
    t=$(date +%s%N 2>/dev/null) || t=""
    case $t in
        ''|*[!0-9]*) printf '%d' "$((SECONDS * 1000000000))" ;;
        *) printf '%s' "$t" ;;
    esac
}

# Find a GNU-time-compatible command that supports -f/-o and %M.  The result
# may contain one space ("busybox time"), so callers invoke it unquoted.
# Returns 1 when no suitable time(1) exists.
ej_find_time() {
    local c
    if [ -n "${EJ_TIME:-}" ]; then
        if $EJ_TIME -f '%M %U %S' true >/dev/null 2>&1; then
            printf '%s' "$EJ_TIME"; return 0
        fi
        return 1
    fi
    for c in /usr/bin/time /bin/time; do
        [ -x "$c" ] || continue
        if "$c" -f '%M %U %S' true >/dev/null 2>&1; then
            printf '%s' "$c"; return 0
        fi
    done
    if command -v busybox >/dev/null 2>&1 &&
       busybox time -f '%M %U %S' true >/dev/null 2>&1; then
        printf 'busybox time'
        return 0
    fi
    return 1
}

# Read "maxrss user sys" produced by time -f '%M %U %S'.
# Sets EJ_RSS (KB), EJ_CPU_U and EJ_CPU_S (seconds, strings).
ej_read_metrics() {
    EJ_RSS=0; EJ_CPU_U=0.00; EJ_CPU_S=0.00
    [ -n "${1:-}" ] && [ -s "$1" ] || return 0
    local line
    # BusyBox time writes a "Command exited with non-zero status N" line
    # before the metrics even with -o; GNU time writes only the last line.
    line=$(tail -n 1 "$1" 2>/dev/null) || return 0
    [ -n "$line" ] || return 0
    read -r EJ_RSS EJ_CPU_U EJ_CPU_S _ <<< "$line" 2>/dev/null || true
    case $EJ_RSS in
        ''|*[!0-9]*) EJ_RSS=0 ;;
    esac
    case $EJ_CPU_U in
        ''|*[!0-9.]*) EJ_CPU_U=0.00 ;;
    esac
    case $EJ_CPU_S in
        ''|*[!0-9.]*) EJ_CPU_S=0.00 ;;
    esac
}

# Run a command in the background, capture output, and collect its metrics.
# usage: ej_run_logged LOG METRICS_FILE TIME_CMD -- COMMAND...
# A non-empty TIME_CMD is split (so "busybox time" works).
#
# The command is launched as its own process-group leader (bash job control)
# so an interrupt/timeout can terminate the whole tree, not just the wrapper.
ej_run_logged() {
    local log=$1 mfile=$2 tcmd=$3
    shift 3
    local pid rc monitor=0
    case $- in *m*) monitor=1 ;; esac
    [ "$monitor" = 1 ] || set -m
    if [ -n "$tcmd" ]; then
        LC_ALL=C $tcmd -o "$mfile" -f '%M %U %S' "$@" \
            >"$log" 2>&1 </dev/null &
    else
        "$@" >"$log" 2>&1 </dev/null &
    fi
    pid=$!
    [ "$monitor" = 1 ] || set +m
    EJ_CHILD_PID=$pid
    EJ_CHILD_PGID=$pid
    rc=0
    wait "$pid" || rc=$?
    EJ_CHILD_PID=""
    EJ_CHILD_PGID=""
    return "$rc"
}

# Print a PID and all of its descendants (one per line) using ps(1).
ej_process_tree() { # pid
    local root=${1:-} seen p pp kids grew
    [ -n "$root" ] || return 0
    seen=" $root "
    printf '%s\n' "$root"
    grew=1
    while [ "$grew" = 1 ]; do
        grew=0
        kids=$( { ps -A -o pid= -o ppid= 2>/dev/null ||
                  ps -axo pid=,ppid= 2>/dev/null; } | while read -r p pp; do
            case " $seen " in *" $p "*) continue ;; esac
            case " $seen " in *" $pp "*) printf '%s\n' "$p" ;; esac
        done)
        for p in $kids; do
            seen="$seen$p "
            printf '%s\n' "$p"
            grew=1
        done
    done
}

# Signal the active test and every descendant/process group it created.
# timeout(1) may put its child in a separate group, so a single group kill
# is not enough; fall back to per-PID kills if ps/job control is unavailable.
ej_kill_child() { # signal
    local sig=${1:-TERM} p tree
    [ -n "${EJ_CHILD_PID:-}" ] || return 0
    tree=$(ej_process_tree "$EJ_CHILD_PID")
    for p in $tree; do
        kill -"$sig" "$p" 2>/dev/null || true
    done
    for p in $tree; do
        kill -"$sig" -- "-$p" 2>/dev/null || true
    done
    return 0
}

# ---------------------------------------------------------------------------
# Test classification and reporting helpers
# ---------------------------------------------------------------------------

# A test is heavy when its first 40 lines carry a "# HEAVY:" / "// HEAVY:"
# marker (or an explicit EJ_HEAVY=1 tag), or when EJ_HEAVY=1 is exported.
ej_is_heavy() {
    local f=${1:-}
    [ -f "$f" ] || return 1
    [ "${EJ_HEAVY:-0}" = 1 ] && return 0
    head -n 40 "$f" 2>/dev/null |
        grep -qE '^[[:space:]]*(#|//|/\*|\*)?[[:space:]]*HEAVY:' && return 0
    head -n 40 "$f" 2>/dev/null |
        grep -qE '(^|[^A-Za-z0-9_])EJ_HEAVY=1([^A-Za-z0-9_]|$)' && return 0
    return 1
}

# A successful test that begins with skip:/SKIP: is reported as skipped.
# (Automake-style exit 77 is handled by the runner directly.)
ej_skip_reason() {
    local first
    [ -s "${1:-}" ] || return 1
    first=$(grep -m 1 -v '^[[:space:]]*$' "$1" 2>/dev/null) || return 1
    printf '%s\n' "$first" |
        grep -qiE '^[[:space:]]*skip([[:space:]:-]|$)' || return 1
    printf '%s' "$first"
}

ej_tail40() {
    if [ -s "${1:-}" ]; then
        tail -n 40 "$1"
    else
        printf '    (no output)\n'
    fi
}

# Classic timeout(1) uses 124; BusyBox/ToyBox report 143 after SIGTERM and
# 137 after SIGKILL.  All three mean "the wrapper gave up on the test".
ej_is_timeout_rc() {
    case ${1:-0} in
        124|137|143) return 0 ;;
        *) return 1 ;;
    esac
}

ej_fmt_ms() {
    local ms=${1:-0}
    if [ "$ms" -ge 1000 ]; then
        printf '%d.%03ds' "$((ms / 1000))" "$((ms % 1000))"
    else
        printf '%dms' "$ms"
    fi
}

# One-line environment summary (never fails when a tool is absent).
ej_environment_line() { # time_cmd [repo_root]
    local cc java bak sma apk d timebin root=${2:-}
    cc=${CC:-cc}; cc=${cc%% *}
    cc=$(command -v "$cc" 2>/dev/null || true)
    java=$(command -v java 2>/dev/null || true)
    bak=$(command -v baksmali 2>/dev/null || true)
    sma=$(command -v smali 2>/dev/null || true)
    apk=$(command -v apksigner 2>/dev/null || true)
    if [ -z "$apk" ] && command -v ej_sdk_tool >/dev/null 2>&1; then
        apk=$(ej_sdk_tool apksigner "$root" 2>/dev/null || true)
    fi
    if [ -z "$apk" ]; then
        for d in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "${HOME:-}/Android/Sdk"; do
            [ -n "$d" ] || continue
            apk=$(ls "$d"/build-tools/*/apksigner 2>/dev/null | tail -n 1)
            [ -n "$apk" ] && break
        done
    fi
    timebin=${1:-}
    printf 'environment: cc=%s java=%s baksmali=%s smali=%s apksigner=%s time=%s\n' \
        "${cc:-missing}" "${java:-missing}" "${bak:-missing}" \
        "${sma:-missing}" "${apk:-missing}" "${timebin:-missing}"
}

# ---------------------------------------------------------------------------
# Summary / JSON output
# ---------------------------------------------------------------------------

# compact summary table; peak_known=0 prints n/a but JSON still uses 0.
ej_print_summary() { # total pass fail skip wall_ms peak rss_known
    local total=$1 pass=$2 fail=$3 skip=$4 wall_ms=$5 peak=$6 known=$7
    local wall_s peak_s
    wall_s=$(ej_fmt_ms "$wall_ms")
    if [ "$known" = 1 ]; then
        peak_s="$peak KB"
    else
        peak_s="n/a"
    fi
    printf '\nsummary:\n'
    printf '  %-6s %-6s %-6s %-6s %-10s %s\n' \
        total pass fail skip wall peak_rss
    printf '  %-6d %-6d %-6d %-6d %-10s %s\n' \
        "$total" "$pass" "$fail" "$skip" "$wall_s" "$peak_s"
}

# Write the machine-readable summary.  Objects must be one JSON object per
# line.  temp-file + rename prevents a half-written report on error.
ej_write_json() { # path total pass fail skip wall_ms peak objects_file
    local path=$1 total=$2 pass=$3 fail=$4 skip=$5 wall_ms=$6 peak=$7 objs=$8
    local wall_s tmp obj first=1
    [ "$wall_ms" -lt 0 ] && wall_ms=0
    wall_s=$(printf '%d.%03d' "$((wall_ms / 1000))" "$((wall_ms % 1000))")
    tmp="${path}.tmp.$$"
    {
        printf '{"total":%d,"pass":%d,"fail":%d,"skip":%d,"wall_s":%s,"peak_rss_kb":%d,"tests":[' \
            "$total" "$pass" "$fail" "$skip" "$wall_s" "$peak"
        while IFS= read -r obj; do
            [ -n "$obj" ] || continue
            [ "$first" = 1 ] || printf ','
            printf '%s' "$obj"
            first=0
        done < "$objs"
        printf ']}\n'
    } > "$tmp" || { rm -f "$tmp"; return 1; }
    mv "$tmp" "$path" || { rm -f "$tmp"; return 1; }
}

# ---------------------------------------------------------------------------
# Discovery and tool setup
# ---------------------------------------------------------------------------

# Resolve the tests directory.  Sets TESTS_DIR and LABEL; returns 1 if the
# EJ_TESTS_DIR override (internal, for the self-test) is not a directory.
ej_resolve_tests_dir() { # root invocation_cwd
    local root=$1 cwd=$2
    if [ -n "${EJ_TESTS_DIR:-}" ]; then
        case $EJ_TESTS_DIR in
            /*) TESTS_DIR=$EJ_TESTS_DIR ;;
            *) TESTS_DIR=$cwd/$EJ_TESTS_DIR ;;
        esac
        TESTS_DIR=$(cd "$TESTS_DIR" 2>/dev/null && pwd) || return 1
        if [ "$TESTS_DIR" = "$root/tests" ]; then
            LABEL=tests
        else
            LABEL=$TESTS_DIR
        fi
    else
        TESTS_DIR="$root/tests"
        LABEL=tests
    fi
    [ -d "$TESTS_DIR" ]
}

# Append one discovered test when it matches the filter.
ej_add_test() { # label filter outfile kind path
    local label=$1 filter=$2 out=$3 kind=$4 p=$5 name
    name="$label/${p##*/}"
    if [ -n "$filter" ] &&
       ! [[ $name =~ $filter ]] &&
       ! [[ ${name##*/} =~ $filter ]]; then
        return 0
    fi
    printf '%s\t%s\t%s\n' "$name" "$kind" "$p" >> "$out"
}

# Populate a TSV of name/kind/path and sort it.  A .c with a matching .sh is
# omitted: the shell wrapper owns compilation and any helper source files.
ej_discover_tests() { # dir label filter outfile
    local dir=$1 label=$2 filter=$3 out=$4 p
    TAB=$(printf '\t')
    : > "$out"
    for p in "$dir"/test_*.sh; do
        [ -e "$p" ] || continue
        ej_add_test "$label" "$filter" "$out" sh "$p"
    done
    for p in "$dir"/test_*.c; do
        [ -e "$p" ] || continue
        [ -f "${p%.c}.sh" ] && continue
        ej_add_test "$label" "$filter" "$out" c "$p"
    done
    LC_ALL=C sort "$out" -o "$out" || true
}

ej_print_list() { # tsv
    local name kind path
    while IFS=$TAB read -r name kind path; do
        [ -n "$name" ] || continue
        if ej_is_heavy "$path"; then
            printf '%s (heavy)\n' "$name"
        else
            printf '%s\n' "$name"
        fi
    done < "$1"
}

ej_setup_timeout() {
    TIMEOUT_BIN=""
    if command -v timeout >/dev/null 2>&1; then
        TIMEOUT_BIN=$(command -v timeout)
    elif command -v gtimeout >/dev/null 2>&1; then
        TIMEOUT_BIN=$(command -v gtimeout)
    else
        printf 'warning: timeout(1) not found; tests run without a timeout\n' >&2
    fi
}

ej_setup_metrics() { # enabled
    METRICS_CMD=""
    TIME_CMD_FOUND=$(ej_find_time) || TIME_CMD_FOUND=""
    [ "${1:-1}" = 1 ] || return 0
    METRICS_CMD=$TIME_CMD_FOUND
    if [ -z "$METRICS_CMD" ]; then
        printf 'metrics: no GNU-compatible time(1); RSS/CPU omitted\n' >&2
    fi
    return 0
}

# ---------------------------------------------------------------------------
# Usage
# ---------------------------------------------------------------------------

ej_usage() {
    cat <<'EOF'
Usage: tests/run_all.sh [options]

Runs every tests/test_*.sh from the repository root with EJ_TEST=1 and
AGENT_EJ=<repo>/agent-ej.  Tests/test_*.c without a matching .sh are compiled
with ${CC:-cc} and run directly.  The harness never builds agent-ej or obj/.

Options:
  --list              list discovered tests and exit (no execution)
  --filter REGEX      run only names (full or basename) matching the ERE
  --fast              skip tests tagged heavy (# HEAVY: or EJ_HEAVY=1)
  --timeout SEC       per-test timeout, default 600
  --fail-fast         stop after the first failure
  --verbose, -v       print captured output for passing tests too
  --json PATH         write the machine-readable summary to PATH
  --no-metrics        do not measure max RSS / CPU (wall time is kept)
  -h, --help          show this help

Environment:
  CC=...              compiler for C-only tests (default: cc)
  EJ_TIME=...         GNU-compatible time command (default: /usr/bin/time,
                      else busybox time; use --no-metrics to disable)
  EJ_HEAVY=1          treat every test as heavy (useful for testing --fast)
  EJ_TESTS_DIR=...    internal discovery override, used by the harness
                      self-test; relative paths are from the invocation cwd

Exit status: 0 all passed/skipped, 1 test or JSON-write failure.
EOF
}
