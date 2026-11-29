/* ZIP integrity, the APK v2/v3 chunked content digest, and JAR manifest
 * digest parsing.  No zip_archive dependency: this works on a memory image. */
#define APK_VERIFY_INTERNAL
#include "apk_verify.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define AV_CHUNK (1024u * 1024u)
static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
uint32_t av_crc32(const uint8_t *p, size_t n) {
    uint32_t c = 0xffffffffu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}
static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap && !err[0]) snprintf(err, cap, "%s", msg);
}
int av_zip_check(const av_zip *z, char *err, size_t cap) {
    if (z->duplicate) { set_err(err, cap, "duplicate ZIP entry name"); return 0; }
    for (uint32_t i = 0; i < z->count; i++) {
        const av_zip_entry *e = &z->entries[i];
        if (e->flags & 0x2041u) { set_err(err, cap, "encrypted ZIP entry"); return 0; }
        if (e->method != 0 && e->method != 8) {
            set_err(err, cap, "unsupported ZIP compression method");
            return 0;
        }
        size_t lh = e->lh_off;
        if (lh > z->cd_off || 30 > z->cd_off - lh) {
            set_err(err, cap, "bad ZIP local header offset");
            return 0;
        }
        size_t off = lh + 30 + le16(z->data + lh + 26) + le16(z->data + lh + 28);
        size_t limit = z->has_block ? z->block_start : z->cd_off;
        if (off > limit || e->comp_size > limit - off) {
            set_err(err, cap, "ZIP entry overlaps the signing block");
            return 0;
        }
        void *p = NULL;
        size_t n = 0;
        if (av_zip_extract(z, e, &p, &n) != 0) {
            set_err(err, cap, "could not inflate ZIP entry");
            return 0;
        }
        int ok = n == e->uncomp_size && av_crc32(p, n) == e->crc;
        free(p);
        if (!ok) { set_err(err, cap, "ZIP entry CRC or size mismatch"); return 0; }
    }
    return 1;
}
/* ---- chunked APK content digest ------------------------------------------- */
static void chunk_hash(int hash, const uint8_t *p, size_t n, uint8_t *out, size_t *olen) {
    uint8_t head[5] = { 0xa5, (uint8_t)n, (uint8_t)(n >> 8),
                        (uint8_t)(n >> 16), (uint8_t)(n >> 24) };
    if (hash == 0) {
        sha256_ctx c;
        sha256_init(&c); sha256_update(&c, head, 5); sha256_update(&c, p, n);
        sha256_final(&c, out); *olen = 32;
    } else {
        av_sha512_ctx c;
        av_sha512_init(&c); av_sha512_update(&c, head, 5); av_sha512_update(&c, p, n);
        av_sha512_final(&c, out); *olen = 64;
    }
}
static void top_update(int hash, void *ctx, const uint8_t *p, size_t n) {
    if (hash == 0) sha256_update((sha256_ctx *)ctx, p, n);
    else av_sha512_update((av_sha512_ctx *)ctx, p, n);
}
int av_apk_digest(const uint8_t *data, size_t size, size_t block_start,
                  size_t cd_off, size_t cd_size, size_t eocd_off,
                  int hash, uint8_t *out, size_t *out_len) {
    if (!data || !out || !out_len || hash < 0 || hash > 1) return -1;
    if (eocd_off + 22 > size) return -1;
    size_t eocd_len = 22 + le16(data + eocd_off + 20);
    if (eocd_len > size - eocd_off) return -1;
    if (block_start > cd_off || cd_off > eocd_off || cd_size > eocd_off - cd_off)
        return -1;
    size_t starts[2] = { 0, cd_off };
    size_t lens[2] = { block_start, cd_size };
    uint64_t chunks = block_start / AV_CHUNK + (block_start % AV_CHUNK != 0);
    chunks += cd_size / AV_CHUNK + (cd_size % AV_CHUNK != 0) + 1;
    uint8_t head[5] = { 0x5a, (uint8_t)chunks, (uint8_t)(chunks >> 8),
                        (uint8_t)(chunks >> 16), (uint8_t)(chunks >> 24) };
    sha256_ctx c256;
    av_sha512_ctx c512;
    void *top = hash == 0 ? (void *)&c256 : (void *)&c512;
    if (hash == 0) sha256_init(&c256); else av_sha512_init(&c512);
    top_update(hash, top, head, 5);
    uint8_t dig[64];
    size_t dlen;
    for (int s = 0; s < 2; s++) {
        size_t len = lens[s], pos = starts[s];
        while (len) {
            size_t take = len > AV_CHUNK ? AV_CHUNK : len;
            chunk_hash(hash, data + pos, take, dig, &dlen);
            top_update(hash, top, dig, dlen);
            pos += take;
            len -= take;
        }
    }
    /* EOCD chunk: central-directory offset replaced by the signing block. */
    uint8_t ehead[5] = { 0xa5, (uint8_t)eocd_len, (uint8_t)(eocd_len >> 8),
                         (uint8_t)(eocd_len >> 16), (uint8_t)(eocd_len >> 24) };
    uint8_t off[4] = { (uint8_t)block_start, (uint8_t)(block_start >> 8),
                       (uint8_t)(block_start >> 16), (uint8_t)(block_start >> 24) };
    if (hash == 0) {
        sha256_ctx c;
        sha256_init(&c); sha256_update(&c, ehead, 5);
        sha256_update(&c, data + eocd_off, 16);
        sha256_update(&c, off, 4);
        sha256_update(&c, data + eocd_off + 20, eocd_len - 20);
        sha256_final(&c, dig); dlen = 32;
    } else {
        av_sha512_ctx c;
        av_sha512_init(&c); av_sha512_update(&c, ehead, 5);
        av_sha512_update(&c, data + eocd_off, 16);
        av_sha512_update(&c, off, 4);
        av_sha512_update(&c, data + eocd_off + 20, eocd_len - 20);
        av_sha512_final(&c, dig); dlen = 64;
    }
    top_update(hash, top, dig, dlen);
    if (hash == 0) sha256_final(&c256, out); else av_sha512_final(&c512, out);
    *out_len = hash == 0 ? 32 : 64;
    return 0;
}
/* ---- JAR manifest / signature-file digest helpers ------------------------- */
static int ci_prefix(const char *s, const char *pfx, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char a = s[i], b = pfx[i];
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return 0;
    }
    return 1;
}
static void eat_eol(const uint8_t **pp, const uint8_t *end) {
    const uint8_t *p = *pp;
    if (p < end && *p == '\r') {
        p++;
        if (p < end && *p == '\n') p++;
    } else if (p < end && *p == '\n') {
        p++;
    }
    *pp = p;
}
/* Logical JAR line: unwrap continuation lines that start with a space.
 * Returns the full length; buf may be truncated to cap-1 bytes. */
static size_t next_line(const uint8_t **pp, const uint8_t *end, char *buf, size_t cap) {
    const uint8_t *p = *pp;
    size_t total = 0;
    for (;;) {
        while (p < end && *p != '\r' && *p != '\n') {
            if (total < cap - 1) buf[total] = (char)*p;
            total++;
            p++;
        }
        eat_eol(&p, end);
        if (p < end && *p == ' ') { p++; continue; }
        break;
    }
    buf[total < cap - 1 ? total : cap - 1] = '\0';
    *pp = p;
    return total;
}
static int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}
static int b64_decode(const char *s, size_t n, uint8_t *out, size_t cap, size_t *olen) {
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '=') break;
        if (c == ' ' || c == '\t') continue;
        int v = b64val(c);
        if (v < 0) return -1;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o >= cap) return -1;
            out[o++] = (uint8_t)(acc >> bits);
        }
    }
    *olen = o;
    return o ? 0 : -1;
}
static int attr_digest(const char *line, size_t len, const char *attr, size_t alen,
                       uint8_t *out, size_t *olen) {
    if (len >= 1024 || len <= alen || !ci_prefix(line, attr, alen)) return 0;
    const char *v = line + alen;
    size_t vn = len - alen;
    while (vn && *v == ' ') { v++; vn--; }
    return b64_decode(v, vn, out, 64, olen) == 0 ? 1 : -1;
}
int av_mf_entry_digest(const uint8_t *mf, size_t mf_len, const uint8_t *name,
                       size_t name_len, uint8_t *digest, size_t *digest_len, int *is256) {
    const uint8_t *p = mf, *end = mf + mf_len;
    char line[1024];
    while (p < end) {
        if (*p == '\r' || *p == '\n') { eat_eol(&p, end); continue; }
        size_t l = next_line(&p, end, line, sizeof(line));
        int match = 0;
        if (l >= 5 && l < sizeof(line) && ci_prefix(line, "Name:", 5)) {
            char *v = line + 5;
            while (*v == ' ') v++;
            size_t vn = strlen(v);
            match = vn == name_len && memcmp(v, name, name_len) == 0;
        }
        if (match) {
            while (p < end && *p != '\r' && *p != '\n') {
                l = next_line(&p, end, line, sizeof(line));
                int rc = attr_digest(line, l, "SHA-256-Digest:", 15, digest, digest_len);
                if (rc == 1) { *is256 = 1; return 1; }
                if (rc < 0) return -1;
                rc = attr_digest(line, l, "SHA1-Digest:", 12, digest, digest_len);
                if (rc == 0) rc = attr_digest(line, l, "SHA-1-Digest:", 13, digest, digest_len);
                if (rc == 1) { *is256 = 0; return 1; }
                if (rc < 0) return -1;
            }
            return 0;
        }
        while (p < end && *p != '\r' && *p != '\n') next_line(&p, end, line, sizeof(line));
    }
    return 0;
}
int av_sf_manifest_digest(const uint8_t *sf, size_t sf_len, uint8_t *digest,
                          size_t *digest_len, int *is256) {
    const uint8_t *p = sf, *end = sf + sf_len;
    char line[1024];
    while (p < end && *p != '\r' && *p != '\n') {
        size_t l = next_line(&p, end, line, sizeof(line));
        int rc = attr_digest(line, l, "SHA-256-Digest-Manifest:", 24, digest, digest_len);
        if (rc == 1) { *is256 = 1; return 1; }
        if (rc < 0) return -1;
        rc = attr_digest(line, l, "SHA1-Digest-Manifest:", 21, digest, digest_len);
        if (rc == 0) rc = attr_digest(line, l, "SHA-1-Digest-Manifest:", 22, digest, digest_len);
        if (rc == 1) { *is256 = 0; return 1; }
        if (rc < 0) return -1;
    }
    return 0;
}
