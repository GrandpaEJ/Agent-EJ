#!/usr/bin/env bash
# Builds and runs the sysinfo agent tool twice: plain (-Wall -Wextra -Werror)
# and ASan/UBSan. Compiles the core module, the tool and vendored cJSON only;
# no Makefile, obj/ or agent-ej dependency. The C main is generated in the temp
# directory so this test owns no extra repo sources.
set -eu

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

OUT_DIR="${TMPDIR:-/tmp}/opencode/sysinfo-tool-work"
mkdir -p "$OUT_DIR"
MAIN="$OUT_DIR/test_sysinfo_tool_main.c"
BIN="$OUT_DIR/test_sysinfo_tool"
SAN="$OUT_DIR/test_sysinfo_tool_san"
PLAIN_JSON="$OUT_DIR/plain.json"
SAN_JSON="$OUT_DIR/san.json"
CC="${CC:-cc}"
CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude -Ivendor/cJSON
        -Ivendor/linenoise -Wall -Wextra -Werror)
SRCS=(src/core/sysinfo.c src/tools/tool_sysinfo.c vendor/cJSON/cJSON.c "$MAIN")

cat > "$MAIN" <<'EOF'
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>

char *execute_sysinfo(cJSON *args);

static int emit(cJSON *args, const char *label) {
    char *s = execute_sysinfo(args);
    if (!s) {
        fprintf(stderr, "execute_sysinfo(%s) returned NULL\n", label);
        return 1;
    }
    printf("%s\n", s);
    free(s);
    return 0;
}

int main(void) {
    if (emit(NULL, "default") != 0) return 1;
    cJSON *args = cJSON_Parse("{\"interval_ms\":50,\"cores\":1}");
    if (!args) return 1;
    int rc = emit(args, "cores");
    cJSON_Delete(args);
    return rc;
}
EOF

check_json() {
    python3 - "$1" <<'EOF'
import json
import sys

lines = [l for l in open(sys.argv[1]).read().splitlines() if l.strip()]
if len(lines) != 2:
    sys.exit("expected 2 JSON lines, got %d" % len(lines))

for i, raw in enumerate(lines):
    low = raw.lower()
    if "nan" in low or "inf" in low:
        sys.exit("line %d contains nan/inf: %s" % (i + 1, raw))
    d = json.loads(raw)
    if d.get("status") != 0:
        sys.exit("line %d status != 0: %r" % (i + 1, d.get("status")))
    if not d.get("mem_total_kb", 0) > 0:
        sys.exit("line %d mem_total_kb <= 0" % (i + 1))
    if not d.get("ncpu", 0) >= 1:
        sys.exit("line %d ncpu < 1" % (i + 1))
    pct = d.get("cpu", {}).get("pct")
    if not isinstance(pct, (int, float)) or not 0 <= pct <= 100:
        sys.exit("line %d cpu.pct out of range: %r" % (i + 1, pct))

first, second = (json.loads(l) for l in lines)
if "cores" in first:
    sys.exit("default call must not include cores")
cores = second.get("cores")
if not isinstance(cores, list) or len(cores) != second["ncpu"]:
    sys.exit("cores length %r != ncpu %r" % (cores if not isinstance(cores, list) else len(cores), second["ncpu"]))
for i, c in enumerate(cores):
    if not isinstance(c, (int, float)) or not 0 <= c <= 100:
        sys.exit("core %d out of range: %r" % (i, c))
print("json ok: ncpu=%d pct=%s cores=%d"
      % (second["ncpu"], second["cpu"]["pct"], len(cores)))
EOF
}

run_suite() {
    bin="$1"
    json="$2"
    echo "+ $bin > $json"
    if "$bin" > "$json"; then
        :
    else
        rc=$?
        echo "FAIL test_sysinfo_tool ($bin exited $rc)"
        return 1
    fi
    cat "$json"
    check_json "$json"
}

echo "+ ${CC} ${CFLAGS[*]} ${SRCS[*]} -o $BIN"
if ! "$CC" "${CFLAGS[@]}" "${SRCS[@]}" -o "$BIN"; then
    echo "FAIL test_sysinfo_tool (plain compile)"
    exit 1
fi
if ! run_suite "$BIN" "$PLAIN_JSON"; then
    echo "FAIL test_sysinfo_tool (plain run)"
    exit 1
fi
echo "ok test_sysinfo_tool (plain)"

echo "+ ${CC} ${CFLAGS[*]} -fsanitize=address,undefined -fno-omit-frame-pointer -g ${SRCS[*]} -o $SAN"
if ! "$CC" "${CFLAGS[@]}" -fsanitize=address,undefined \
        -fno-omit-frame-pointer -g "${SRCS[@]}" -o "$SAN"; then
    echo "FAIL test_sysinfo_tool (sanitizer compile)"
    exit 1
fi
export ASAN_OPTIONS=detect_leaks=1
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1
if ! run_suite "$SAN" "$SAN_JSON"; then
    echo "FAIL test_sysinfo_tool (asan/ubsan run)"
    exit 1
fi
echo "ok test_sysinfo_tool (asan/ubsan)"
