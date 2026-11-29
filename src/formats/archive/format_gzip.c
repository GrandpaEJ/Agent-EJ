/* GZIP reader: header flags (FEXTRA/FNAME/FCOMMENT/FHCRC), concatenated
 * members, per-member CRC-32 + ISIZE validation and a hard output cap.  The
 * actual inflate is the existing zip_inflate_capped(); deflate stream lengths
 * come from gzip_deflate_end(). */
#include "archive.h"
#include "../zip/format_zip_internal.h"

#include <stdlib.h>
#include <string.h>

typedef int (*gz_member_fn)(void *ud, const uint8_t *stream, size_t clen,
                            uint32_t isize, uint32_t crc);

uint32_t archive_crc32(const void *data, size_t size) {
    uint32_t tab[256], c = 0xffffffffu;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t v = i;
        for (int k = 0; k < 8; k++) v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0);
        tab[i] = v;
    }
    const uint8_t *p = data;
    for (size_t i = 0; i < size; i++) c = tab[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int all_zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) if (p[i]) return 0;
    return 1;
}

static int gz_header(const uint8_t *d, size_t n, size_t *hlen) {
    if (!d || n < 10 || d[0] != 0x1f || d[1] != 0x8b || d[2] != 8) return -1;
    uint8_t flg = d[3];
    if (flg & 0xe0) return -1;                 /* reserved flag bits */
    size_t p = 10;
    if (flg & 4) {
        if (n - p < 2) return -1;
        size_t xlen = (size_t)d[p] | ((size_t)d[p + 1] << 8);
        p += 2;
        if (xlen > n - p) return -1;
        p += xlen;
    }
    if (flg & 8) {
        while (p < n && d[p]) p++;
        if (p >= n) return -1;
        p++;
    }
    if (flg & 16) {
        while (p < n && d[p]) p++;
        if (p >= n) return -1;
        p++;
    }
    if (flg & 2) {
        if (n - p < 2) return -1;
        uint32_t want = (uint32_t)d[p] | ((uint32_t)d[p + 1] << 8);
        if ((archive_crc32(d, p) & 0xffff) != want) return -1;
        p += 2;
    }
    *hlen = p;
    return 0;
}

/* Walk every member.  A NULL callback only measures ISIZE; otherwise the
 * callback receives the raw deflate payload and expected CRC. */
static int gz_members(const uint8_t *d, size_t n, size_t max_out,
                      gz_member_fn fn, void *ud, size_t *total_out) {
    if (!d || !n || !max_out) return -1;
    size_t p = 0, total = 0;
    while (p < n) {
        if (all_zero(d + p, n - p)) break;
        size_t hlen;
        if (gz_header(d + p, n - p, &hlen) != 0) return -1;
        size_t clen;
        if (gzip_deflate_end(d + p + hlen, n - p - hlen, &clen) != 0) return -1;
        size_t rest = n - p - hlen;
        if (clen > rest || rest - clen < 8) return -1;
        const uint8_t *tr = d + p + hlen + clen;
        uint32_t crc = rd32le(tr), isize = rd32le(tr + 4);
        if (isize > max_out - total) return -1;
        if (fn && fn(ud, d + p + hlen, clen, isize, crc) != 0) return -1;
        total += isize;
        p += hlen + clen + 8;
    }
    if (p == 0) return -1;
    *total_out = total;
    return 0;
}

size_t gzip_stream_size(const uint8_t *data, size_t size, size_t max_out) {
    size_t total = 0;
    size_t cap = max_out ? max_out : ARCHIVE_GZIP_MAX_OUT;
    if (gz_members(data, size, cap, NULL, NULL, &total) != 0) return SIZE_MAX;
    return total;
}

typedef struct {
    uint8_t *out;
    size_t len;
    size_t cap;
    size_t max;
} gz_acc;

static int gz_append(void *ud, const uint8_t *stream, size_t clen,
                     uint32_t isize, uint32_t crc) {
    gz_acc *a = ud;
    if ((size_t)isize > a->max - a->len) return -1;
    size_t got = 0;
    uint8_t *m = zip_inflate_capped(stream, clen, isize ? (size_t)isize : 1, &got);
    if (!m || got != (size_t)isize || archive_crc32(m, got) != crc) {
        free(m);
        return -1;
    }
    if (got) {
        size_t need = a->len + got;
        if (need > a->cap) {
            size_t ncap = a->cap ? a->cap * 2 : 4096;
            while (ncap < need && ncap <= a->max / 2) ncap *= 2;
            if (ncap > a->max) ncap = a->max;
            if (ncap < need) { free(m); return -1; }
            uint8_t *p = realloc(a->out, ncap);
            if (!p) { free(m); return -1; }
            a->out = p;
            a->cap = ncap;
        }
        memcpy(a->out + a->len, m, got);
        a->len += got;
    }
    free(m);
    return 0;
}

void *gzip_stream_decode(const uint8_t *data, size_t size, size_t max_out,
                         size_t *out_size) {
    if (!out_size) return NULL;
    *out_size = 0;
    gz_acc a = {0};
    a.max = max_out ? max_out : ARCHIVE_GZIP_MAX_OUT;
    size_t total = 0;
    if (gz_members(data, size, a.max, gz_append, &a, &total) != 0 ||
        a.len != total) {
        free(a.out);
        return NULL;
    }
    if (!a.out) {
        a.out = malloc(1);
        if (!a.out) return NULL;
    }
    *out_size = a.len;
    return a.out;
}

int gzip_decompress_file(const char *in_path, const char *out_path,
                         size_t max_out) {
    uint8_t *data = NULL;
    size_t size = 0;
    if (!in_path || !out_path ||
        archive_map_file(in_path, &data, &size) != 0 || !data) return -1;
    size_t n = 0;
    void *out = gzip_stream_decode(data, size,
                                   max_out ? max_out : ARCHIVE_GZIP_MAX_OUT, &n);
    archive_unmap_file(data, size);
    if (!out) return -1;
    int r = archive_write_atomic(out_path, out, n);
    free(out);
    return r;
}
