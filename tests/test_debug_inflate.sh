#!/usr/bin/env bash
# tests/test_debug_inflate.c is an ad-hoc Huffman/bit-trace program, not a
# regression test.  Its private Huffman table is built LSB-first but decoded
# MSB-first, so it reports "FAIL at li=" on valid deflate streams; the product
# inflater is covered by test_zip_deflate.sh.  It only runs when requested:
#
#   EJ_DEBUG_INFLATE=1 ./tests/run_all.sh --filter test_debug_inflate
#
# The default path is a clean skip, so the tracer cannot look like a product
# failure just because its /tmp fixture is absent.
set -eu
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "${EJ_DEBUG_INFLATE:-0}" != 1 ]; then
    echo "skip: ad-hoc inflate tracer; set EJ_DEBUG_INFLATE=1 to run"
    exit 0
fi
# shellcheck source=tests/sdk.sh
. "$ROOT/tests/sdk.sh"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/ej-debug-inflate.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT
command -v zip >/dev/null 2>&1 || { echo "skip: zip not found"; exit 0; }
command -v python3 >/dev/null 2>&1 || { echo "skip: python3 not found"; exit 0; }
CC_CMD=${CC:-cc}

# Deterministic, highly compressible single-entry archive.
mkdir -p "$OUT/tree"
{
    printf 'hello debug inflate\n'
    i=0
    while [ "$i" -lt 200 ]; do
        printf '%s\n' 'BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB'
        i=$((i + 1))
    done
} > "$OUT/tree/hello.txt"
rm -f "$OUT/test_deflate.zip"
(cd "$OUT/tree" && zip -q -9 "$OUT/test_deflate.zip" hello.txt)

# The tracer expects the raw deflate payload, not the whole ZIP.
python3 - "$OUT/test_deflate.zip" "$OUT/compressed.bin" <<'PY'
import struct, sys
data = open(sys.argv[1], 'rb').read()
eocd = data.rfind(b'PK\x05\x06')
if eocd < 0:
    raise SystemExit('no EOCD')
cd = struct.unpack_from('<I', data, eocd + 16)[0]
if struct.unpack_from('<I', data, cd)[0] != 0x02014b50:
    raise SystemExit('no central directory entry')
method = struct.unpack_from('<H', data, cd + 10)[0]
comp = struct.unpack_from('<I', data, cd + 20)[0]
lh = struct.unpack_from('<I', data, cd + 42)[0]
if method != 8:
    raise SystemExit('fixture entry is not deflated')
nlen, elen = struct.unpack_from('<HH', data, lh + 26)
off = lh + 30 + nlen + elen
open(sys.argv[2], 'wb').write(data[off:off + comp])
PY

# shellcheck disable=SC2086
ej_timeout "${EJ_TOOL_TIMEOUT:-120}" $CC_CMD -std=c11 -D_POSIX_C_SOURCE=200809L \
    -I"$ROOT/include" -o "$OUT/test_debug_inflate" \
    "$ROOT/tests/test_debug_inflate.c"
TRACE="$(ej_timeout "${EJ_TOOL_TIMEOUT:-120}" "$OUT/test_debug_inflate" \
    "$OUT/compressed.bin" 2>&1)" || {
    printf '%s\n' "$TRACE"
    echo "FAIL: inflate tracer exited non-zero"
    exit 1
}
printf '%s\n' "$TRACE"
case "$TRACE" in
    *"BFINAL="*"BTYPE="*"Decoded:"*) ;;
    *) echo "FAIL: tracer did not reach the decode trace"; exit 1 ;;
esac
case "$TRACE" in
    *"FAIL at li="*|*"ERR "*)
        echo "FAIL: tracer could not decode the deflate stream"; exit 1 ;;
esac
echo "ok: inflate tracer decoded the fixture"
