#!/usr/bin/env bash
# Native APK verification tests.
#
# Builds the self-contained unit test with ASan+UBSan.  If a working
# agent-ej binary, openssl, zip and python3 are available, it also builds a
# tiny APK, signs it (v1+v2+v3), verifies it, and checks tamper/truncation
# negatives.  Otherwise the C test's in-memory ZIP is the fixture.
#
# Usage: tests/test_apk_verify.sh [path-to-agent-ej]
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
AGENTX="${1:-$ROOT/agent-ej}"
CC="${CC:-gcc}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/agent-ej-verify.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
PASS=0
FAIL=0
SKIP=0
ok() { PASS=$((PASS+1)); printf '  ok   - %s\n' "$1"; }
bad() { FAIL=$((FAIL+1)); printf '  FAIL - %s\n' "$1"; }
skip() { SKIP=$((SKIP+1)); printf '  skip - %s\n' "$1"; }

printf '== native APK verification test ==\n'
SRCS="$ROOT/src/android/apk/format_apk_verify.c
$ROOT/src/android/apk/format_apk_verify_block.c
$ROOT/src/android/apk/format_apk_verify_cert.c
$ROOT/src/android/apk/format_apk_verify_digest.c
$ROOT/src/android/apk/format_apk_verify_zip.c
$ROOT/src/crypto/rsa_verify.c
$ROOT/src/crypto/sha1.c
$ROOT/src/crypto/sha256.c
$ROOT/src/formats/zip/format_zip_inflate.c"

$CC -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -fsanitize=address,undefined -I"$ROOT/include" -I"$ROOT/src/android/smali" \
    -o "$WORK/test_apk_verify" "$ROOT/tests/test_apk_verify.c" $SRCS || {
    printf 'could not build test_apk_verify\n' >&2; exit 2; }

if ASAN_OPTIONS=detect_leaks=1 "$WORK/test_apk_verify"; then
    ok "unit tests (RSA vector, cert, SHA-512, CRC, ZIP)"
else
    bad "unit tests"
fi

field() { printf '%s\n' "$1" | tr ' ' '\n' | grep "^$2=" | cut -d= -f2; }
check_field() { # output field expected label
    local got; got="$(field "$1" "$2")"
    if [ "$got" = "$3" ]; then ok "$4 ($2=$3)"; else bad "$4 (got $2=$got)"; fi
}
run() { ASAN_OPTIONS=detect_leaks=1 "$WORK/test_apk_verify" "$1" 2>&1 || true; }

build_fixture() {
    command -v openssl >/dev/null 2>&1 && command -v zip >/dev/null 2>&1 &&
        [ -x "$AGENTX" ] || return 1
    openssl genrsa -traditional -out "$WORK/key.pem" 2048 >/dev/null 2>&1 || return 1
    openssl pkcs8 -topk8 -nocrypt -in "$WORK/key.pem" -out "$WORK/key8.pem" >/dev/null 2>&1 || return 1
    openssl req -new -x509 -key "$WORK/key.pem" -subj "/CN=Agent-EJ Verify/O=Agent EJ" \
        -days 3650 -outform DER -out "$WORK/cert.der" >/dev/null 2>&1 || return 1
    cat > "$WORK/manifest.xml" <<'XML'
<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="com.agentx.verify">
    <uses-sdk android:minSdkVersion="24" android:targetSdkVersion="34" />
    <application android:label="Verify Test" />
</manifest>
XML
    "$AGENTX" tool axml_assemble src="$WORK/manifest.xml" out="$WORK/AndroidManifest.xml" \
        >/dev/null 2>&1 || return 1
    mkdir -p "$WORK/tree" && printf 'hello agent-ej\n' > "$WORK/tree/hello.txt"
    cp "$WORK/AndroidManifest.xml" "$WORK/tree/"
    ( cd "$WORK/tree" && zip -q -X "$WORK/base.zip" hello.txt AndroidManifest.xml ) || return 1
    cp "$WORK/base.zip" "$WORK/signed.apk"
    "$AGENTX" tool resign_apk path="$WORK/signed.apk" scheme=v1,v2,v3 \
        key="$WORK/key8.pem" cert="$WORK/cert.der" >/dev/null 2>&1 || return 1
    [ -f "$WORK/signed.apk.signed" ]
}

if build_fixture; then
    APK="$WORK/signed.apk.signed"
    OUT="$(run "$APK")"
    check_field "$OUT" rc 0 "signed APK verifies"
    check_field "$OUT" v2 1 "v2 cryptographic verification"
    check_field "$OUT" v3 1 "v3 cryptographic verification"
    check_field "$OUT" v31 -1 "v3.1 absent"
    check_field "$OUT" v1 1 "v1 digest consistency"
    check_field "$OUT" zip 1 "ZIP integrity"
    WANT="$(sha256sum "$WORK/cert.der" | cut -d' ' -f1)"
    check_field "$OUT" sha256 "$WANT" "certificate SHA-256"

    if command -v python3 >/dev/null 2>&1; then
        python3 - "$APK" "$WORK" <<'PY'
import hashlib, struct, subprocess, sys
src, work = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
i = d.rfind(b'PK\x05\x06')
cd = struct.unpack_from('<I', d, i + 16)[0]
sz = struct.unpack_from('<Q', d, cd - 24)[0]
block = cd - sz - 8
# 1. one content byte -> v2/v3 + ZIP CRC must fail
a = bytearray(d); j = a.find(b'hello agent-ej'); a[j] ^= 1
open(work + '/content-bad.apk', 'wb').write(a)
# 2. one byte inside v2 signed data -> v2 signature/digest must fail
a = bytearray(d); a[block + 8 + 8 + 4 + 4 + 4 + 10] ^= 1
open(work + '/sig-bad.apk', 'wb').write(a)
# 3. truncated signing block (keep CD/EOCD, remove 100 block bytes)
cut = block + 8 + 100
a = d[:cut] + d[cd:]
e = a.rfind(b'PK\x05\x06')
struct.pack_into('<I', a, e + 16, cut)
open(work + '/block-trunc.apk', 'wb').write(a)

# 4. hand-built blocks using RSA PKCS#1 SHA-512 (0x0104): v2 and v3.1
base = bytearray(open(work + '/base.zip', 'rb').read())
i = base.rfind(b'PK\x05\x06')
cd_off = struct.unpack_from('<I', base, i + 16)[0]
cd_size = struct.unpack_from('<I', base, i + 12)[0]
eocd = bytearray(base[i:])
struct.pack_into('<I', eocd, 16, cd_off)
def chunked(parts):
    chunks = []
    for part in parts:
        for off in range(0, len(part), 1048576):
            c = part[off:off + 1048576]
            chunks.append(hashlib.sha512(b'\xa5' + struct.pack('<I', len(c)) + c).digest())
    return hashlib.sha512(b'\x5a' + struct.pack('<I', len(chunks)) + b''.join(chunks)).digest()
dig = chunked([bytes(base[:cd_off]), bytes(base[cd_off:cd_off + cd_size]), bytes(eocd)])
cert = open(work + '/cert.der', 'rb').read()
def lp(b): return struct.pack('<I', len(b)) + b
def signed_apk(block_id, v3):
    sd = lp(lp(struct.pack('<I', 0x0104) + lp(dig))) + lp(lp(cert))
    if v3: sd += struct.pack('<II', 24, 0x7fffffff)
    sd += lp(b'')
    if not v3: sd += lp(b'')  # apksig appends an empty field to v2 signed data
    sig = subprocess.check_output(['openssl', 'dgst', '-sha512', '-sign',
                                   work + '/key8.pem'], input=sd)
    spki = subprocess.check_output(
        'openssl x509 -in %s/cert.der -inform DER -pubkey -noout | '
        'openssl pkey -pubin -outform DER' % work, shell=True)
    signer = lp(sd)
    if v3: signer += struct.pack('<II', 24, 0x7fffffff)
    signer += lp(lp(struct.pack('<I', 0x0104) + lp(sig))) + lp(spki)
    value = lp(lp(signer))
    pair = struct.pack('<Q', len(value) + 4) + struct.pack('<I', block_id) + value
    size = len(pair) + 24
    block = struct.pack('<Q', size) + pair + struct.pack('<Q', size) + b'APK Sig Block 42'
    a = bytearray(base[:cd_off] + block + base[cd_off:])
    e = a.rfind(b'PK\x05\x06')
    struct.pack_into('<I', a, e + 16, cd_off + len(block))
    return a
open(work + '/sha512-v2.apk', 'wb').write(signed_apk(0x7109871a, False))
open(work + '/sha512-v31.apk', 'wb').write(signed_apk(0x1b93ad61, True))
PY
        OUT="$(run "$WORK/content-bad.apk")"
        check_field "$OUT" v2 0 "modified content fails v2"
        check_field "$OUT" zip 0 "modified content fails ZIP CRC"
        OUT="$(run "$WORK/sig-bad.apk")"
        check_field "$OUT" v2 0 "modified signed-data fails v2"
        OUT="$(run "$WORK/block-trunc.apk")"
        check_field "$OUT" rc 0 "truncated block does not crash"
        check_field "$OUT" v2 -1 "truncated block has no v2"
        OUT="$(run "$WORK/sha512-v2.apk")"
        check_field "$OUT" v2 1 "hand-built v2 SHA-512 signature verifies"
        OUT="$(run "$WORK/sha512-v31.apk")"
        check_field "$OUT" v31 1 "hand-built v3.1 SHA-512 signature verifies"
    else
        skip "python3 not installed - tamper/truncation cases skipped"
    fi
else
    skip "agent-ej/openssl/zip not available - signed-APK fixture skipped"
    # Use any APK fixture that may exist; report but do not demand a scheme.
    FIX="$(find "$ROOT/apk" /tmp/opencode -maxdepth 2 -name '*.apk' 2>/dev/null | head -1)"
    if [ -n "$FIX" ]; then
        OUT="$(run "$FIX")"
        if [ "$(field "$OUT" rc)" = "0" ]; then
            ok "existing fixture $FIX inspected (zip=$(field "$OUT" zip))"
        else
            bad "existing fixture $FIX unreadable"
        fi
    else
        skip "no APK fixture - in-memory ZIP fixture covers zip_ok/absent signatures"
    fi
fi

printf '== pass=%d fail=%d skip=%d ==\n' "$PASS" "$FAIL" "$SKIP"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
