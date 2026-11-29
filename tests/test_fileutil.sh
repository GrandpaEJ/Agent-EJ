#!/usr/bin/env bash
# Build and run the native file utility tests (plain + ASan/UBSan).
# Scratch builds live under /tmp/opencode/fileutil-work; no repo objects are
# touched and agent-ej is never built.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CC="${CC:-cc}"
WORK="${TMPDIR:-/tmp}/opencode/fileutil-work/run-$$"
rm -rf "$WORK"
mkdir -p "$WORK" || { echo "FAIL - cannot create $WORK"; exit 1; }
trap 'rm -rf "$WORK"' EXIT

CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L
        -I"$ROOT/include" -I"$ROOT/vendor/cJSON"
        -Wall -Wextra -Werror -g)
SRC=("$ROOT/tests/test_fileutil.c"
     "$ROOT/src/core/md5.c" "$ROOT/src/core/fileutil.c"
     "$ROOT/src/core/fileutil_hash.c" "$ROOT/src/core/fileutil_rename.c"
     "$ROOT/src/core/fileutil_scan.c" "$ROOT/src/crypto/sha256.c"
     "$ROOT/src/tools/tool_fileutil.c"
     "$ROOT/vendor/cJSON/cJSON.c")

run() { # label, extra flags...
    local label="$1"
    shift
    local bin="$WORK/t-$label"
    echo "== $label build"
    if ! "$CC" "${CFLAGS[@]}" "$@" -o "$bin" "${SRC[@]}"; then
        echo "FAIL - $label build"
        return 1
    fi
    echo "== $label run"
    if TMPDIR="$WORK" ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
       UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 "$bin"; then
        echo "ok   - $label"
        return 0
    fi
    echo "FAIL - $label run"
    return 1
}

FAIL=0
run plain -O2 || FAIL=1
if "$CC" "${CFLAGS[@]}" -fsanitize=address,undefined -fno-omit-frame-pointer \
        -o "$WORK/probe" "${SRC[@]}" >/dev/null 2>&1; then
    rm -f "$WORK/probe"
    run san -O1 -fsanitize=address,undefined -fno-omit-frame-pointer || FAIL=1
else
    echo "skip - sanitizers unavailable"
fi

echo "== effective line limits"
python3 - "$ROOT" <<'PY' || FAIL=1
import re, sys
root = sys.argv[1]
files = ["src/core/md5.c", "src/core/fileutil.c", "src/core/fileutil_hash.c",
         "src/core/fileutil_rename.c", "src/core/fileutil_scan.c",
         "src/tools/tool_fileutil.c"]
bad = []
for name in files:
    s = open(root + "/" + name, encoding="utf-8").read()
    s = re.sub(r"/\*.*?\*/", "", s, flags=re.S)
    s = re.sub(r"//[^\n]*", "", s)
    n = sum(1 for line in s.splitlines() if line.strip())
    print(f"LOC {name}: {n}")
    if n > 250:
        bad.append(name)
if bad:
    print("FAIL over 250 effective lines: " + ", ".join(bad))
    sys.exit(1)
PY

if [ "$FAIL" -eq 0 ]; then
    echo "ok: all fileutil tests passed"
else
    echo "FAIL: fileutil tests"
fi
exit "$FAIL"
