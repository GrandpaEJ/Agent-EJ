#!/usr/bin/env bash
# Builds and runs the standalone process-metrics test.
# Self-contained: needs only a C compiler plus include/metrics.h and
# src/core/metrics.c (no Makefile, no obj/ dependency).
set -eu

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

OUT_DIR="${TMPDIR:-/tmp}/opencode/metrics-work"
mkdir -p "$OUT_DIR"
BIN="$OUT_DIR/test_metrics"

if ! "${CC:-cc}" -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude -Wall -Wextra \
        src/core/metrics.c tests/test_metrics.c -o "$BIN"; then
    echo "FAIL test_metrics (compile)"
    exit 1
fi

if "$BIN"; then
    echo "ok test_metrics"
else
    rc=$?
    echo "FAIL test_metrics (exit $rc)"
    exit "$rc"
fi
