/* In-memory ZIP32 central-directory parser for APK verification.
 * Supports apk_verify_mem() without the file-only zip_archive API; the local
 * headers are validated here and data is inflated through zip_inflate_capped()
 * with a per-entry ceiling. */
#define APK_VERIFY_INTERNAL
#include "apk_verify.h"

#include <stdlib.h>
#include <string.h>

void *zip_inflate_capped(const uint8_t *in, size_t in_len, size_t max_out,
                         size_t *out_size);

/* Untrusted APK entries are capped independently of their declared size. */
#define AV_MAX_UNCOMPRESSED ((size_t)256 << 20)

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) {
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static int find_eocd(const uint8_t *d, size_t n, size_t *off) {
    if (n < 22) return -1;
    size_t lo = n > 65557 ? n - 65557 : 0;
    for (size_t i = n - 22;; i--) {
        if (le32(d + i) == 0x06054b50u && i + 22 + le16(d + i + 20) == n) {
            *off = i;
            return 0;
        }
        if (i == lo) break;
    }
    return -1;
}

const uint8_t *av_zip_name(const av_zip *z, const av_zip_entry *e) {
    return z->data + e->name_off;
}

static uint32_t name_hash(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static int mark_duplicates(av_zip *z) {
    uint32_t cap = 1;
    while (cap < z->count * 2) cap <<= 1;
    uint32_t *tab = calloc(cap, sizeof(*tab));
    if (!tab) return -1;
    for (uint32_t i = 0; i < z->count; i++) {
        av_zip_entry *e = &z->entries[i];
        const uint8_t *nm = av_zip_name(z, e);
        uint32_t h = name_hash(nm, e->name_len) & (cap - 1);
        while (tab[h]) {
            av_zip_entry *o = &z->entries[tab[h] - 1];
            if (o->name_len == e->name_len &&
                memcmp(av_zip_name(z, o), nm, e->name_len) == 0) {
                z->duplicate = 1;
                break;
            }
            h = (h + 1) & (cap - 1);
        }
        if (!tab[h]) tab[h] = i + 1;
    }
    free(tab);
    return 0;
}

static int parse_entry(av_zip *z, size_t p, av_zip_entry *e) {
    const uint8_t *d = z->data;
    if (p > z->eocd_off || 46 > z->eocd_off - p) return -1;
    if (le32(d + p) != 0x02014b50u) return -1;
    uint32_t nl = le16(d + p + 28), el = le16(d + p + 30), cl = le16(d + p + 32);
    if (nl == 0 || nl > z->eocd_off - p - 46) return -1;
    if (el + cl > z->eocd_off - p - 46 - nl) return -1;
    e->flags = (uint16_t)le16(d + p + 8);
    e->method = (uint16_t)le16(d + p + 10);
    e->crc = le32(d + p + 16);
    e->comp_size = le32(d + p + 20);
    e->uncomp_size = le32(d + p + 24);
    e->name_off = (uint32_t)(p + 46);
    e->name_len = (uint16_t)nl;
    e->lh_off = le32(d + p + 42);
    for (uint32_t i = 0; i < nl; i++)
        if (d[p + 46 + i] == 0) return -1;
    size_t lh = e->lh_off;
    if (lh > z->cd_off || 30 > z->cd_off - lh) return -1;
    if (le32(d + lh) != 0x04034b50u) return -1;
    uint32_t lnl = le16(d + lh + 26), lel = le16(d + lh + 28);
    if (lnl + lel > z->cd_off - lh - 30) return -1;
    if (e->comp_size > z->cd_off - lh - 30 - lnl - lel) return -1;
    if (le16(d + lh + 8) != e->method) return -1;
    if (lnl != nl || memcmp(d + lh + 30, d + p + 46, nl) != 0) return -1;
    if (!(e->flags & 8)) {
        if (le32(d + lh + 14) != e->crc || le32(d + lh + 18) != e->comp_size ||
            le32(d + lh + 22) != e->uncomp_size) return -1;
    }
    return 0;
}

int av_zip_parse(av_zip *z, const uint8_t *data, size_t size) {
    memset(z, 0, sizeof(*z));
    z->data = data;
    z->size = size;
    if (!data || size < 22 || size > 0xffffffffu) return -1;
    if (find_eocd(data, size, &z->eocd_off) != 0) return -1;
    const uint8_t *e = data + z->eocd_off;
    if (le16(e + 4) != 0 || le16(e + 6) != 0) return -1;
    uint32_t n = le16(e + 10);
    if (n != le16(e + 8) || n == 0) return -1;
    z->cd_size = le32(e + 12);
    z->cd_off = le32(e + 16);
    if (z->cd_off > z->eocd_off || z->cd_size != z->eocd_off - z->cd_off) return -1;
    if (z->cd_off >= 24 && memcmp(data + z->cd_off - 16, "APK Sig Block 42", 16) == 0) {
        uint64_t bs = le64(data + z->cd_off - 24);
        if (bs >= 24 && bs <= z->cd_off - 8 &&
            le64(data + z->cd_off - (size_t)bs - 8) == bs) {
            z->has_block = 1;
            z->block_start = z->cd_off - (size_t)bs - 8;
        }
    }
    z->count = n;
    z->entries = calloc(n, sizeof(*z->entries));
    if (!z->entries) return -1;
    size_t p = z->cd_off;
    for (uint32_t i = 0; i < n; i++) {
        if (parse_entry(z, p, &z->entries[i]) != 0) { av_zip_free(z); return -1; }
        p += 46 + z->entries[i].name_len + le16(data + p + 30) + le16(data + p + 32);
    }
    if (p != z->cd_off + z->cd_size || mark_duplicates(z) != 0) {
        av_zip_free(z);
        return -1;
    }
    return 0;
}

void av_zip_free(av_zip *z) {
    if (!z) return;
    free(z->entries);
    memset(z, 0, sizeof(*z));
}

int av_zip_extract(const av_zip *z, const av_zip_entry *e, void **out, size_t *out_len) {
    *out = NULL;
    *out_len = 0;
    size_t lh = e->lh_off;
    if (lh > z->cd_off || 30 > z->cd_off - lh) return -1;
    size_t off = lh + 30 + le16(z->data + lh + 26) + le16(z->data + lh + 28);
    if (off > z->cd_off || e->comp_size > z->cd_off - off) return -1;
    const uint8_t *src = z->data + off;
    if (e->flags & 1) return -1;                    /* encrypted */
    if (e->uncomp_size > AV_MAX_UNCOMPRESSED) return -1;
    if (e->method == 0) {
        if (e->comp_size != e->uncomp_size) return -1;
        uint8_t *p = malloc(e->uncomp_size ? e->uncomp_size : 1);
        if (!p) return -1;
        if (e->uncomp_size) memcpy(p, src, e->uncomp_size);
        *out = p;
        *out_len = e->uncomp_size;
        return 0;
    }
    if (e->method != 8) return -1;
    if (e->uncomp_size == 0 && e->comp_size == 0) {
        *out = malloc(1);
        return *out ? 0 : -1;
    }
    size_t got = 0;
    void *p = zip_inflate_capped(src, e->comp_size, e->uncomp_size, &got);
    if (!p || got != e->uncomp_size) {
        free(p);
        return -1;
    }
    *out = p;
    *out_len = got;
    return 0;
}
