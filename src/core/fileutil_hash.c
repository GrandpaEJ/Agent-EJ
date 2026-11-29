/*
 * fileutil_hash.c — streaming file hashes plus the tiny JSON writer shared by
 * the other fileutil translation units.  SHA-256 comes from crypto.h; the
 * SHA-1 and CRC-32 helpers here are local (static) so no crypto/zip state is
 * shared or duplicated as a mutable global.
 */
#include "fileutil.h"
#include "crypto.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FU_IO_BLOCK (64u * 1024u)

/* ------------------------------------------------------------- JSON writer */
static int jreserve(fu_json *j, size_t extra) {
    if (j->oom) return -1;
    if (extra > SIZE_MAX - j->len - 1) { j->oom = 1; return -1; }
    size_t need = j->len + extra + 1;
    if (need <= j->cap) return 0;
    size_t cap = j->cap ? j->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) { cap = need; break; }
        cap *= 2;
    }
    char *p = realloc(j->buf, cap);
    if (!p) { j->oom = 1; return -1; }
    j->buf = p;
    j->cap = cap;
    return 0;
}

static void jputc(fu_json *j, char c) {
    if (jreserve(j, 1) != 0) return;
    j->buf[j->len++] = c;
    j->buf[j->len] = '\0';
}

void fu_json_init(fu_json *j) { memset(j, 0, sizeof(*j)); }

void fu_json_free(fu_json *j) {
    free(j->buf);
    memset(j, 0, sizeof(*j));
}

void fu_json_add(fu_json *j, const char *s) {
    if (!s) return;
    size_t n = strlen(s);
    if (jreserve(j, n) != 0) return;
    memcpy(j->buf + j->len, s, n);
    j->len += n;
    j->buf[j->len] = '\0';
}

void fu_json_num(fu_json *j, uint64_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);
    if (n > 0) fu_json_add(j, tmp);
}

void fu_json_str(fu_json *j, const char *s) {
    fu_json_add(j, "\"");
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            switch (*p) {
            case '"':  fu_json_add(j, "\\\""); break;
            case '\\': fu_json_add(j, "\\\\"); break;
            case '\b': fu_json_add(j, "\\b");  break;
            case '\f': fu_json_add(j, "\\f");  break;
            case '\n': fu_json_add(j, "\\n");  break;
            case '\r': fu_json_add(j, "\\r");  break;
            case '\t': fu_json_add(j, "\\t");  break;
            default:
                if (*p < 0x20) {
                    char esc[7];
                    snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)*p);
                    fu_json_add(j, esc);
                } else {
                    jputc(j, (char)*p);
                }
            }
        }
    }
    fu_json_add(j, "\"");
}

char *fu_json_take(fu_json *j) {
    char *out = j->buf;
    if (j->oom) {
        free(out);
        out = NULL;
    }
    memset(j, 0, sizeof(*j));
    return out;
}

/* ------------------------------------------------------------- SHA-1 (local) */
typedef struct {
    uint32_t h[5];
    uint64_t bytes;
    uint8_t  buf[64];
    size_t   fill;
} fu_sha1;

static uint32_t rotl32(uint32_t x, unsigned n) {
    return (x << n) | (x >> (32 - n));
}

static void sha1_block(uint32_t h[5], const uint8_t b[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)b[i * 4] << 24) | ((uint32_t)b[i * 4 + 1] << 16) |
               ((uint32_t)b[i * 4 + 2] << 8) | (uint32_t)b[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++)
        w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (bb & c) | (~bb & d); k = 0x5a827999u; }
        else if (i < 40) { f = bb ^ c ^ d;           k = 0x6ed9eba1u; }
        else if (i < 60) { f = (bb & c) | (bb & d) | (c & d); k = 0x8f1bbcdcu; }
        else             { f = bb ^ c ^ d;           k = 0xca62c1d6u; }
        uint32_t t = rotl32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rotl32(bb, 30); bb = a; a = t;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e;
}

static void sha1_init(fu_sha1 *c) {
    c->h[0] = 0x67452301u; c->h[1] = 0xefcdab89u; c->h[2] = 0x98badcfeu;
    c->h[3] = 0x10325476u; c->h[4] = 0xc3d2e1f0u;
    c->bytes = 0;
    c->fill = 0;
}

static void sha1_update(fu_sha1 *c, const uint8_t *p, size_t len) {
    if (len == 0) return;
    c->bytes += (uint64_t)len;
    if (c->fill != 0) {
        size_t need = 64 - c->fill;
        if (need > len) need = len;
        memcpy(c->buf + c->fill, p, need);
        c->fill += need; p += need; len -= need;
        if (c->fill == 64) { sha1_block(c->h, c->buf); c->fill = 0; }
    }
    while (len >= 64) { sha1_block(c->h, p); p += 64; len -= 64; }
    if (len != 0) { memcpy(c->buf, p, len); c->fill = len; }
}

static void sha1_final(fu_sha1 *c, uint8_t out[20]) {
    uint64_t bits = c->bytes * 8u;
    size_t i = c->fill;
    c->buf[i++] = 0x80;
    if (i > 56) {
        while (i < 64) c->buf[i++] = 0;
        sha1_block(c->h, c->buf);
        i = 0;
    }
    while (i < 56) c->buf[i++] = 0;
    for (int k = 0; k < 8; k++)
        c->buf[56 + k] = (uint8_t)(bits >> (56 - k * 8));
    sha1_block(c->h, c->buf);
    for (int k = 0; k < 5; k++) {
        out[k * 4]     = (uint8_t)(c->h[k] >> 24);
        out[k * 4 + 1] = (uint8_t)(c->h[k] >> 16);
        out[k * 4 + 2] = (uint8_t)(c->h[k] >> 8);
        out[k * 4 + 3] = (uint8_t)c->h[k];
    }
}

/* ------------------------------------------------------------- CRC-32 */
static void crc32_fill(uint32_t table[256]) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1u) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
        table[i] = c;
    }
}

static uint32_t crc32_update(uint32_t crc, const uint32_t table[256],
                             const uint8_t *p, size_t n) {
    while (n--) crc = table[(crc ^ *p++) & 0xffu] ^ (crc >> 8);
    return crc;
}

/* ------------------------------------------------------------- file hashing */
static void to_hex(const uint8_t *d, size_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hx[d[i] >> 4];
        out[i * 2 + 1] = hx[d[i] & 15];
    }
    out[n * 2] = '\0';
}

static int add_token(char *out, size_t cap, size_t *used, int *first,
                     const char *name, const char *hex) {
    int n = snprintf(out + *used, cap - *used, "%s%s=%s",
                     *first ? "" : " ", name, hex);
    if (n < 0 || (size_t)n >= cap - *used) return -1;
    *used += (size_t)n;
    *first = 0;
    return 0;
}

int hash_file(const char *path, unsigned algos, char *out, size_t cap) {
    if (!path || !out || cap == 0 || algos == 0 || (algos & ~FU_HASH_ALL))
        return -1;

    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;
    FILE *fp = fdopen(fd, "rb");
    if (!fp) { close(fd); return -1; }
    uint8_t *buf = malloc(FU_IO_BLOCK);
    if (!buf) { fclose(fp); return -1; }

    md5_ctx md5c;
    sha256_ctx sha256c;
    fu_sha1 sha1c;
    uint32_t crc = 0xffffffffu, table[256];
    if (algos & FU_HASH_MD5) md5_init(&md5c);
    if (algos & FU_HASH_SHA256) sha256_init(&sha256c);
    if (algos & FU_HASH_SHA1) sha1_init(&sha1c);
    if (algos & FU_HASH_CRC32) crc32_fill(table);

    size_t n;
    int bad = 0;
    while ((n = fread(buf, 1, FU_IO_BLOCK, fp)) != 0) {
        if (algos & FU_HASH_MD5) md5_update(&md5c, buf, n);
        if (algos & FU_HASH_SHA1) sha1_update(&sha1c, buf, n);
        if (algos & FU_HASH_SHA256) sha256_update(&sha256c, buf, n);
        if (algos & FU_HASH_CRC32) crc = crc32_update(crc, table, buf, n);
    }
    if (ferror(fp)) bad = 1;
    fclose(fp);
    free(buf);
    if (bad) return -1;

    uint8_t digest[32];
    char hex[65];
    size_t used = 0;
    int first = 1;
    out[0] = '\0';
    if (algos & FU_HASH_MD5) {
        md5_final(&md5c, digest);
        to_hex(digest, 16, hex);
        if (add_token(out, cap, &used, &first, "md5", hex) != 0) return -1;
    }
    if (algos & FU_HASH_SHA1) {
        sha1_final(&sha1c, digest);
        to_hex(digest, 20, hex);
        if (add_token(out, cap, &used, &first, "sha1", hex) != 0) return -1;
    }
    if (algos & FU_HASH_SHA256) {
        sha256_final(&sha256c, digest);
        to_hex(digest, 32, hex);
        if (add_token(out, cap, &used, &first, "sha256", hex) != 0) return -1;
    }
    if (algos & FU_HASH_CRC32) {
        crc ^= 0xffffffffu;
        snprintf(hex, sizeof(hex), "%08x", (unsigned)crc);
        if (add_token(out, cap, &used, &first, "crc32", hex) != 0) return -1;
    }
    return 0;
}
