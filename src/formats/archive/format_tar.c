/* TAR reader: ustar prefixes, GNU long-name/long-link records, PAX x/g
 * path/linkpath/size records, checksum validation and bounded extraction.
 * Everything is parsed in place over the caller's read-only mapping. */
#include "archive.h"

#include <stdlib.h>
#include <string.h>

#define TAR_BLOCK 512u
#define TAR_MAX_NAME 65535u

typedef struct {
    char *name;
    char *link;
    int has_size;
    uint64_t size;
} tar_pending;

static int tar_octal(const uint8_t *p, size_t n, uint64_t *out) {
    size_t i = 0;
    while (i < n && (p[i] == ' ' || p[i] == '\0')) i++;
    uint64_t v = 0;
    for (; i < n; i++) {
        if (p[i] == '\0' || p[i] == ' ') break;
        if (p[i] < '0' || p[i] > '7' || v > (UINT64_MAX - 7) / 8) return -1;
        v = v * 8 + (uint64_t)(p[i] - '0');
    }
    for (; i < n; i++)
        if (p[i] != '\0' && p[i] != ' ') return -1;
    *out = v;
    return 0;
}

/* GNU base-256 sizes start with 0x80; 0x40 in the first byte marks a negative
 * value, which this reader does not accept. */
static int tar_size_field(const uint8_t *p, size_t n, uint64_t *out) {
    if (!(p[0] & 0x80)) return tar_octal(p, n, out);
    if (p[0] & 0x40) return -1;
    uint64_t v = p[0] & 0x3f;
    for (size_t i = 1; i < n; i++) {
        if (v > (UINT64_MAX >> 8)) return -1;
        v = (v << 8) | p[i];
    }
    *out = v;
    return 0;
}

static size_t field_copy(char *dst, size_t cap, const uint8_t *src, size_t n) {
    size_t l = 0;
    while (l < n && src[l]) l++;
    if (l >= cap) l = cap - 1;
    memcpy(dst, src, l);
    dst[l] = '\0';
    return l;
}

static int is_zero(const uint8_t *h) {
    for (size_t i = 0; i < TAR_BLOCK; i++) if (h[i]) return 0;
    return 1;
}

int archive_tar_header_ok(const uint8_t *h, size_t size) {
    if (!h || size < TAR_BLOCK) return 0;
    uint64_t stored;
    if (tar_octal(h + 148, 8, &stored) != 0) return 0;
    uint64_t us = 0;
    int64_t ss = 0;
    for (size_t i = 0; i < TAR_BLOCK; i++) {
        unsigned char c = (i >= 148 && i < 156) ? ' ' : h[i];
        us += c;
        ss += (signed char)c;
    }
    return stored == us || (ss >= 0 && stored == (uint64_t)ss);
}

static void pending_clear(tar_pending *p) {
    free(p->name);
    free(p->link);
    p->name = NULL;
    p->link = NULL;
    p->has_size = 0;
    p->size = 0;
}

static int owned_text(char **dst, const uint8_t *src, size_t n) {
    size_t l = 0;
    while (l < n && src[l]) l++;
    if (l > TAR_MAX_NAME) return -1;
    char *s = malloc(l + 1);
    if (!s) return -1;
    memcpy(s, src, l);
    s[l] = '\0';
    free(*dst);
    *dst = s;
    return 0;
}

static int pax_decimal(const uint8_t *p, size_t n, uint64_t *out) {
    if (n == 0) return -1;
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9' || v > (UINT64_MAX - 9) / 10) return -1;
        v = v * 10 + (uint64_t)(p[i] - '0');
    }
    *out = v;
    return 0;
}

static int pax_parse(const uint8_t *d, size_t n, tar_pending *p) {
    size_t off = 0;
    while (off < n) {
        size_t start = off;
        uint64_t len = 0;
        int digits = 0;
        while (off < n && d[off] >= '0' && d[off] <= '9') {
            if (len > (UINT64_MAX - 9) / 10) return -1;
            len = len * 10 + (uint64_t)(d[off] - '0');
            off++;
            digits++;
        }
        if (!digits || off >= n || d[off] != ' ') return -1;
        off++;
        if (len < (uint64_t)(off - start) + 2) return -1;
        if (len > n - start) return -1;
        size_t end = start + (size_t)len;
        if (d[end - 1] != '\n') return -1;
        size_t eq = (size_t)-1;
        for (size_t i = off; i + 1 < end; i++)
            if (d[i] == '=') { eq = i; break; }
        if (eq != (size_t)-1) {
            const char *key = (const char *)d + off;
            size_t klen = eq - off;
            const char *val = (const char *)d + eq + 1;
            size_t vlen = end - 1 - (eq + 1);
            if (klen == 4 && memcmp(key, "path", 4) == 0) {
                if (owned_text(&p->name, (const uint8_t *)val, vlen) != 0) return -1;
            } else if (klen == 8 && memcmp(key, "linkpath", 8) == 0) {
                if (owned_text(&p->link, (const uint8_t *)val, vlen) != 0) return -1;
            } else if (klen == 4 && memcmp(key, "size", 4) == 0) {
                if (pax_decimal((const uint8_t *)val, vlen, &p->size) != 0) return -1;
                p->has_size = 1;
            }
        }
        off = end;
    }
    return 0;
}

static int round_blocks(size_t n, size_t *out) {
    if (n > SIZE_MAX - (TAR_BLOCK - 1)) return -1;
    *out = (n + TAR_BLOCK - 1) & ~(size_t)(TAR_BLOCK - 1);
    return 0;
}

tar_archive *tar_open_mem(const uint8_t *data, size_t size) {
    if (!data || size < TAR_BLOCK) return NULL;
    tar_archive *t = tar_new(data, size);
    if (!t) return NULL;
    tar_pending p = {0};
    size_t pos = 0;
    while (size - pos >= TAR_BLOCK) {
        const uint8_t *h = data + pos;
        if (is_zero(h)) break;
        if (!archive_tar_header_ok(h, TAR_BLOCK)) goto fail;
        uint64_t hsize;
        if (tar_size_field(h + 124, 12, &hsize) != 0) goto fail;
        if (hsize > size - pos - TAR_BLOCK) goto fail;
        size_t dlen = (size_t)hsize;
        unsigned char type = h[156];
        size_t blocks;
        if (round_blocks(dlen, &blocks) != 0 || blocks > size - pos - TAR_BLOCK)
            goto fail;
        if (type == 'L' || type == 'K') {
            if (dlen > TAR_MAX_NAME) goto fail;
            if (owned_text(type == 'L' ? &p.name : &p.link,
                           data + pos + TAR_BLOCK, dlen) != 0) goto fail;
            pos += TAR_BLOCK + blocks;
            continue;
        }
        if (type == 'x' || type == 'g') {
            if (pax_parse(data + pos + TAR_BLOCK, dlen, &p) != 0) goto fail;
            pos += TAR_BLOCK + blocks;
            continue;
        }
        char nm[101], px[156], base[257];
        field_copy(nm, sizeof(nm), h, 100);
        field_copy(px, sizeof(px), h + 345, 155);
        if (memcmp(h + 257, "ustar", 5) != 0) px[0] = '\0';
        size_t pl = strlen(px), nl = strlen(nm);
        if (pl) {
            memcpy(base, px, pl);
            base[pl] = '/';
            memcpy(base + pl + 1, nm, nl);
            base[pl + 1 + nl] = '\0';
        } else {
            memcpy(base, nm, nl + 1);
        }
        int regular = type == '\0' || type == '0' || type == '7';
        uint64_t eff = (regular && p.has_size) ? p.size : hsize;
        if (eff > size - pos - TAR_BLOCK) goto fail;
        const char *name = p.name ? p.name : base;
        char link[101];
        field_copy(link, sizeof(link), h + 157, 100);
        const char *ln = p.link ? p.link : link;
        int dir = type == '5' ||
                  (regular && name[0] && name[strlen(name) - 1] == '/');
        if (type == '5' || type == '2' || type == '1' || regular) {
            if (*name && tar_add_entry(t, name, ln, (size_t)eff,
                                       pos + TAR_BLOCK, type, dir) != 0) goto fail;
        }
        uint64_t phys = hsize;
        if (regular && p.has_size && p.size > phys) phys = p.size;
        if (phys > size - pos - TAR_BLOCK) goto fail;
        pending_clear(&p);
        size_t adv = blocks;
        if (regular) {
            if (round_blocks((size_t)phys, &adv) != 0 ||
                adv > size - pos - TAR_BLOCK) goto fail;
        }
        pos += TAR_BLOCK + adv;
    }
    pending_clear(&p);
    return t;
fail:
    pending_clear(&p);
    tar_close(t);
    return NULL;
}
