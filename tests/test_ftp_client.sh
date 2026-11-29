#!/usr/bin/env bash
# Native FTP client tests: build the C client + native server in /tmp, start
# the server on 127.0.0.1:0 from inside the test (pthread), then exercise
# connect/list/get/put/rename/delete/mkdir plus error paths.  Plain and
# ASan/UBSan builds.  No Makefile or obj/ writes.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${FTPC_WORK:-/tmp/opencode/ftpc-work}/run.$$"
CC="${CC:-cc}"
FAIL=0
rm -rf "$WORK"
mkdir -p "$WORK"
cd "$ROOT"

cleanup() { rm -rf "$WORK"; }
trap cleanup EXIT INT TERM

fail() { echo "FAIL: $*"; FAIL=1; }

check_loc() {
    local f n
    for f in include/ftp_client.h src/net/ftp_client.c src/net/ftp_client_cmd.c \
             src/net/ftp_client_data.c src/tools/tool_ftp_client.c \
             tests/test_ftp_client.c; do
        n=$(awk '
            { line = $0; sub(/^[ \t]+/, "", line)
              if (line == "" || line ~ /^\/\*/ || line ~ /^\*/ ||
                  line ~ /^\*\// || line ~ /^\/\//) next
              n++ }
            END { print n }' "$f")
        if [ "$n" -gt 250 ]; then
            fail "$f has $n effective lines (limit 250)"
        fi
    done
}

build() {
    local out=$1
    shift
    local -a extra=("$@")
    if ! "$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -I"$ROOT/include" \
            -Wall -Wextra -Werror -pthread "${extra[@]}" \
            -o "$WORK/$out" \
            tests/test_ftp_client.c src/net/ftp_client.c \
            src/net/ftp_client_cmd.c src/net/ftp_client_data.c \
            src/net/ftp_server.c src/net/ftp_server_cmd.c \
            src/net/ftp_server_data.c src/net/ftp_server_fs.c \
            src/net/ftp_server_socket.c; then
        echo "FAIL: compile $out"
        exit 1
    fi
}

run_suite() {
    local bin=$1 label=$2 dir="$WORK/data-$2"
    rm -rf "$dir"
    mkdir -p "$dir"
    echo "== $label"
    if ! "$WORK/$bin" "$dir" >"$WORK/$label.log" 2>&1; then
        cat "$WORK/$label.log"
        fail "$label client suite"
    else
        tail -n 2 "$WORK/$label.log"
    fi
}

check_loc
build ftpc -O2
build ftpc_san -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer

run_suite ftpc plain
rm -rf "$WORK/data-asan"
mkdir -p "$WORK/data-asan"
if ! ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" \
     UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
     "$WORK/ftpc_san" "$WORK/data-asan" >"$WORK/asan.log" 2>&1; then
    cat "$WORK/asan.log"
    fail "asan/ubsan client suite"
else
    tail -n 2 "$WORK/asan.log"
fi

if [ "$FAIL" -eq 0 ]; then
    echo "ok: FTP client tests passed (plain + ASan/UBSan)"
else
    echo "FAIL: FTP client tests"
fi
exit "$FAIL"
