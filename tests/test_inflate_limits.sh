#!/bin/sh
# Malformed-stream, output-cap and decompression/CPU-bomb limits for the
# hand-written inflater, under ASan/UBSan. Usage: tests/test_inflate_limits.sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
T=${TMPDIR:-/tmp/opencode}/agent-ej-inflate-limits.$$
mkdir -p "$T"
trap 'rm -rf "$T"' EXIT INT TERM
CC=${CC:-cc}

"$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -Wall -Wextra \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -I"$ROOT/include" -I"$ROOT/src/android/smali" \
    -o "$T/limits" "$ROOT/tests/test_inflate_fuzz.c" \
    "$ROOT/src/formats/zip/format_zip_deflate.c" \
    "$ROOT/src/formats/zip/format_zip_huff.c" \
    "$ROOT/src/formats/zip/format_zip_inflate.c"

ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1 \
    timeout 30 "$T/limits" limits

# --- ZIP declared-size enforcement (format_zip_extract.c) -----------------
# lying.zip has two deflated entries whose central/local headers claim 32
# bytes: one stream expands to 64 MiB, the other really produces 10 bytes.
# Both must be rejected; a 64 MiB allocation for the first one fails the RSS
# check. normal.zip must still extract byte-identically.
python3 - "$T" <<'PY'
import os, struct, sys, zipfile
d = sys.argv[1]
exp = os.path.join(d, "expected")
os.makedirs(exp, exist_ok=True)
a = b"hello from a normal deflate entry\n"
b = b"normal payload line\n" * 4000
c = b"stored bytes " * 100
with zipfile.ZipFile(os.path.join(d, "normal.zip"), "w") as z:
    z.writestr("a.txt", a, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("big.txt", b, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("stored.bin", c, compress_type=zipfile.ZIP_STORED)
    z.writestr("empty.txt", b"", compress_type=zipfile.ZIP_DEFLATED)
for name, data in (("a.txt", a), ("big.txt", b), ("stored.bin", c), ("empty.txt", b"")):
    open(os.path.join(exp, name), "wb").write(data)

# Valid ZIP written to a non-seekable sink: local sizes are zero and the
# sizes live in a data descriptor; central-directory sizes are authoritative.
class Sink:
    def __init__(self):
        self.data = bytearray()
    def write(self, b):
        self.data += b
        return len(b)
    def flush(self):
        pass
    def tell(self):
        raise OSError("unseekable")
    def seek(self, *args):
        raise OSError("unseekable")
desc = b"data descriptor payload\n" * 100
sink = Sink()
with zipfile.ZipFile(sink, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("desc.txt", desc)
open(os.path.join(d, "descriptor.zip"), "wb").write(sink.data)
open(os.path.join(exp, "desc.txt"), "wb").write(desc)
# Same stream with both central sizes zeroed: the descriptor sizes are not
# recoverable, so extraction must reject it instead of returning empty data.
data = bytearray(sink.data)
eocd = data.rfind(b"PK\x05\x06")
p = struct.unpack_from("<I", data, eocd + 16)[0]
while data[p:p + 4] == b"PK\x01\x02":
    nl, el, cl = struct.unpack_from("<HHH", data, p + 28)
    if bytes(data[p + 46:p + 46 + nl]) == b"desc.txt":
        struct.pack_into("<I", data, p + 20, 0)
        struct.pack_into("<I", data, p + 24, 0)
        break
    p += 46 + nl + el + cl
else:
    raise SystemExit("descriptor fixture missing")
open(os.path.join(d, "descriptor_zero.zip"), "wb").write(data)

bomb = b"\0" * (64 * 1024 * 1024)
under = b"0123456789"
lying = os.path.join(d, "lying.zip")
with zipfile.ZipFile(lying, "w") as z:
    z.writestr("lie.bin", bomb, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("under.bin", under, compress_type=zipfile.ZIP_DEFLATED)
del bomb
data = bytearray(open(lying, "rb").read())
eocd = data.rfind(b"PK\x05\x06")
assert eocd >= 0
off = struct.unpack_from("<I", data, eocd + 16)[0]
patched = 0
while data[off:off + 4] == b"PK\x01\x02":
    nlen, elen, clen = struct.unpack_from("<HHH", data, off + 28)
    name = bytes(data[off + 46:off + 46 + nlen]).decode()
    if name in ("lie.bin", "under.bin"):
        struct.pack_into("<I", data, off + 24, 32)          # CDFH size
        lh = struct.unpack_from("<I", data, off + 42)[0]
        struct.pack_into("<I", data, lh + 22, 32)           # LFH size
        patched += 1
    off += 46 + nlen + elen + clen
assert patched == 2, patched
open(lying, "wb").write(data)

# bad.zip: every entry has a different local/central mismatch.  Each must be
# rejected before any data is trusted; several were accepted by the old reader.
bad_entries = [
    ("local_comp.bin", b"local comp mismatch\n" * 8, zipfile.ZIP_DEFLATED),
    ("central_comp.bin", b"central comp mismatch\n" * 8, zipfile.ZIP_DEFLATED),
    ("name_mismatch.bin", b"name mismatch\n", zipfile.ZIP_DEFLATED),
    ("name_len.bin", b"name length mismatch\n", zipfile.ZIP_DEFLATED),
    ("method_mismatch.bin", b"method mismatch\n", zipfile.ZIP_DEFLATED),
    ("stored_bad.bin", b"stored size mismatch\n" * 8, zipfile.ZIP_STORED),
    ("zip64_local.bin", b"zip64 sentinel\n", zipfile.ZIP_DEFLATED),
    ("encrypted_local.bin", b"encrypted flag\n", zipfile.ZIP_DEFLATED),
    ("past_eof.bin", b"past eof\n", zipfile.ZIP_DEFLATED),
]
bad = os.path.join(d, "bad.zip")
with zipfile.ZipFile(bad, "w") as z:
    for nm, payload, method in bad_entries:
        z.writestr(nm, payload, compress_type=method)
data = bytearray(open(bad, "rb").read())

def central(name):
    eocd = data.rfind(b"PK\x05\x06")
    p = struct.unpack_from("<I", data, eocd + 16)[0]
    while data[p:p + 4] == b"PK\x01\x02":
        nl, el, cl = struct.unpack_from("<HHH", data, p + 28)
        if bytes(data[p + 46:p + 46 + nl]).decode() == name:
            return p
        p += 46 + nl + el + cl
    raise SystemExit("missing central entry " + name)

def local(name):
    return struct.unpack_from("<I", data, central(name) + 42)[0]

p = central("local_comp.bin")
l = local("local_comp.bin")
comp = struct.unpack_from("<I", data, p + 20)[0]
struct.pack_into("<I", data, l + 18, comp + 7)      # local > central
p = central("central_comp.bin")
struct.pack_into("<I", data, p + 20, 0x7fffffff)    # central past EOF
p = central("name_mismatch.bin")
l = local("name_mismatch.bin")
nl = struct.unpack_from("<H", data, l + 26)[0]
data[l + 30 + nl - 1] ^= 1
p = central("name_len.bin")
l = local("name_len.bin")
nl = struct.unpack_from("<H", data, l + 26)[0]
struct.pack_into("<H", data, l + 26, nl - 1)
p = central("method_mismatch.bin")
l = local("method_mismatch.bin")
struct.pack_into("<H", data, l + 8, 9)
p = central("stored_bad.bin")
l = local("stored_bad.bin")
comp = struct.unpack_from("<I", data, p + 20)[0]
struct.pack_into("<I", data, p + 24, comp + 5)
struct.pack_into("<I", data, l + 22, comp + 5)
p = central("zip64_local.bin")
l = local("zip64_local.bin")
struct.pack_into("<I", data, l + 18, 0xffffffff)
p = central("encrypted_local.bin")
l = local("encrypted_local.bin")
flags = struct.unpack_from("<H", data, l + 6)[0]
struct.pack_into("<H", data, l + 6, flags | 1)
p = central("past_eof.bin")
struct.pack_into("<I", data, p + 42, len(data) - 3)
open(bad, "wb").write(data)
PY

cat > "$T/zipcheck.c" <<'EOF'
#include "formats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>

static int fail(const char *m) { fprintf(stderr, "FAIL: %s\n", m); return 1; }

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    zip_archive *za = zip_open(argv[2]);
    if (!za) return fail("zip_open");
    int rc = 0;
    if (strcmp(argv[1], "dump") == 0 && argc == 5) {
        size_t n = 0;
        void *p = zip_extract_entry(za, atoi(argv[3]), &n);
        if (!p) rc = fail("zip_extract_entry");
        else {
            FILE *f = fopen(argv[4], "wb");
            if (!f || fwrite(p, 1, n, f) != n) rc = fail("write");
            if (f) fclose(f);
            free(p);
        }
    } else if (strcmp(argv[1], "all") == 0) {
        if (zip_extract_all(za, argv[3]) != 0) rc = fail("zip_extract_all");
    } else if (strcmp(argv[1], "reject") == 0) {
        for (int i = 0; i < zip_get_num_entries(za); i++) {
            size_t n = 0;
            void *p = zip_extract_entry(za, i, &n);
            if (p) {
                fprintf(stderr, "FAIL: entry %d accepted (%zu bytes)\n", i, n);
                free(p);
                rc = 1;
            }
        }
        if (rc == 0 && zip_extract_all(za, argv[3]) != 0)
            rc = fail("zip_extract_all");
        for (int i = 0; rc == 0 && i < zip_get_num_entries(za); i++) {
            const char *name = zip_get_entry_name(za, i);
            char path[1100];
            snprintf(path, sizeof(path), "%s/%s", argv[3], name ? name : "?");
            if (access(path, F_OK) == 0) {
                fprintf(stderr, "FAIL: rejected entry was written: %s\n", path);
                rc = 1;
            }
        }
        if (rc == 0) {
            struct rusage ru;
            if (getrusage(RUSAGE_SELF, &ru) != 0) rc = fail("getrusage");
            else {
                long rss_kb = ru.ru_maxrss;
#ifdef __APPLE__
                rss_kb /= 1024;                 /* macOS reports bytes */
#endif
                printf("entries rejected, peak RSS %ld KB\n", rss_kb);
                if (rss_kb > 32 * 1024) rc = fail("oversized allocation");
            }
        }
    } else rc = 2;
    zip_close(za);
    return rc;
}
EOF

cat > "$T/avcheck.c" <<'EOF'
#define APK_VERIFY_INTERNAL
#include "apk_verify.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return 2; }
    uint8_t *buf = malloc((size_t)n ? (size_t)n : 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf); fclose(f); return 2;
    }
    fclose(f);
    av_zip z;
    if (av_zip_parse(&z, buf, (size_t)n) != 0) {
        fprintf(stderr, "FAIL: av_zip_parse rejected the fixture\n");
        free(buf);
        return 1;
    }
    uint32_t count = z.count;
    int rc = count == 2 ? 0 : 1;
    for (uint32_t i = 0; i < count; i++) {
        void *p = NULL;
        size_t len = 0;
        if (av_zip_extract(&z, &z.entries[i], &p, &len) == 0 || p) {
            fprintf(stderr, "FAIL: verifier accepted entry %u (%zu bytes)\n", i, len);
            free(p);
            rc = 1;
        }
    }
    av_zip_free(&z);
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) rc = 1;
    else {
        long rss_kb = ru.ru_maxrss;
#ifdef __APPLE__
        rss_kb /= 1024;
#endif
        printf("verifier rejected %u entries, peak RSS %ld KB\n", count, rss_kb);
        if (rss_kb > 32 * 1024) rc = 1;
    }
    free(buf);
    return rc;
}
EOF

"$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O2 -g -Wall -Wextra \
    -I"$ROOT/include" -I"$ROOT/src/android/smali" \
    -o "$T/zipcheck" "$T/zipcheck.c" \
    "$ROOT/src/formats/zip/format_zip.c" \
    "$ROOT/src/formats/zip/format_zip_extract.c" \
    "$ROOT/src/formats/zip/format_zip_inflate.c"
"$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O2 -g -Wall -Wextra \
    -I"$ROOT/include" -I"$ROOT/src/android/smali" \
    -o "$T/avcheck" "$T/avcheck.c" \
    "$ROOT/src/android/apk/format_apk_verify_zip.c" \
    "$ROOT/src/formats/zip/format_zip_inflate.c"

cat > "$T/toolcheck.c" <<'EOF'
#include "formats.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>

int zip_entry_decode(zip_archive *za, int index, uint8_t **out,
                     size_t *out_len, uint32_t *crc);

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    zip_archive *za = zip_open(argv[1]);
    if (!za) return 2;
    int count = zip_get_num_entries(za);
    int rc = count == 2 ? 0 : 1;
    for (int i = 0; i < count; i++) {
        uint8_t *buf = NULL;
        size_t len = 0;
        uint32_t crc = 0;
        if (zip_entry_decode(za, i, &buf, &len, &crc) == 0) {
            fprintf(stderr, "FAIL: tool accepted entry %d (%zu bytes)\n", i, len);
            free(buf);
            rc = 1;
        }
    }
    zip_close(za);
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 1;
    long rss_kb = ru.ru_maxrss;
#ifdef __APPLE__
    rss_kb /= 1024;
#endif
    printf("tool rejected %d entries, peak RSS %ld KB\n", count, rss_kb);
    return rc || rss_kb > 32 * 1024;
}
EOF

"$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 -O2 -g \
    -Wall -Wextra -I"$ROOT/include" -I"$ROOT/vendor/cJSON" \
    -I"$ROOT/vendor/linenoise" -I"$ROOT/src/android/smali" \
    -I"$ROOT/src/android/arsc" -I"$ROOT/src/formats/zip" \
    -o "$T/toolcheck" "$T/toolcheck.c" \
    "$ROOT/src/tools/tool_zip_util.c" "$ROOT"/src/formats/zip/*.c \
    "$ROOT/vendor/cJSON/cJSON.c"

for idx in 0 1 2 3; do
    case $idx in
        0) name=a.txt ;;
        1) name=big.txt ;;
        2) name=stored.bin ;;
        3) name=empty.txt ;;
    esac
    "$T/zipcheck" dump "$T/normal.zip" "$idx" "$T/got_$name"
    cmp "$T/expected/$name" "$T/got_$name"
done
"$T/zipcheck" all "$T/normal.zip" "$T/out"
for name in a.txt big.txt stored.bin empty.txt; do
    cmp "$T/expected/$name" "$T/out/$name"
done
"$T/zipcheck" dump "$T/descriptor.zip" 0 "$T/got_desc.txt"
cmp "$T/expected/desc.txt" "$T/got_desc.txt"
"$T/zipcheck" all "$T/descriptor.zip" "$T/desc_out"
cmp "$T/expected/desc.txt" "$T/desc_out/desc.txt"
echo "zip data descriptor: central sizes used, content byte-identical"
"$T/zipcheck" reject "$T/descriptor_zero.zip" "$T/desc_bad"
test ! -e "$T/desc_bad/desc.txt"
echo "zip data descriptor: unrecoverable zero sizes rejected"

"$T/zipcheck" reject "$T/lying.zip" "$T/badout"
test ! -e "$T/badout/lie.bin"
test ! -e "$T/badout/under.bin"
echo "zip declared-size: normal entries byte-identical, lying entries rejected"

"$T/zipcheck" reject "$T/bad.zip" "$T/badout2"
for name in local_comp.bin central_comp.bin name_mismatch.bin name_len.bin \
            method_mismatch.bin stored_bad.bin zip64_local.bin \
            encrypted_local.bin past_eof.bin; do
    test ! -e "$T/badout2/$name"
done
echo "zip local/central validation: all mismatch fixtures rejected"

"$T/avcheck" "$T/lying.zip"
"$T/toolcheck" "$T/lying.zip"
