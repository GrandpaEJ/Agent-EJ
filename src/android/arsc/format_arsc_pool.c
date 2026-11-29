#include "format_arsc_pool.h"
#include "format_arsc_fmt.h"
#include <stdlib.h>
#include <string.h>

/*
 * Validates one ResStringPool chunk against the bytes available after it in
 * the containing chunk.  Checks the header, the offset table and every string
 * (including its NUL terminator) before anything dereferences the pool.  This
 * is the trust boundary for both the arsc_parse() reader and the model loader;
 * returns 1 on success and stores the string count when count_out is set.
 */
int arsc_pool_check(const uint8_t *pool, uint32_t avail, uint32_t *count_out) {
    if (!pool || avail < 28) return 0;
    uint16_t hdr = arsc_f16(pool + 2);
    uint32_t chunk = arsc_f32(pool + 4);
    if (chunk < 28 || chunk > avail || hdr < 28 || hdr > chunk) return 0;
    uint32_t count = arsc_f32(pool + 8);
    uint32_t flags = arsc_f32(pool + 16);
    uint32_t strs = arsc_f32(pool + 20);
    if (strs > chunk || strs < hdr) return 0;
    /* The offset table occupies [hdr, strs); it must not overlap the data. */
    if ((uint64_t)count * 4u > (uint64_t)strs - hdr) return 0;

    uint32_t data_size = chunk - strs;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t off = arsc_f32(pool + hdr + (size_t)i * 4);
        if (off >= data_size) return 0;
        const uint8_t *p = pool + strs + off;
        size_t rem = (size_t)data_size - off;
        if (flags & (1u << 8)) {
            size_t pos = (*p & 0x80) ? 2u : 1u;
            if (pos >= rem) return 0;
            uint32_t blen;
            if (p[pos] & 0x80) {
                if (rem - pos < 2) return 0;
                blen = ((uint32_t)(p[pos] & 0x7F) << 8) | p[pos + 1];
                pos += 2;
            } else {
                blen = p[pos];
                pos += 1;
            }
            if ((uint64_t)blen + 1u > (uint64_t)(rem - pos)) return 0;
            if (p[pos + blen] != 0) return 0;
        } else {
            if (rem < 2) return 0;
            uint32_t len = arsc_f16(p);
            if ((uint64_t)len * 2u + 2u > (uint64_t)rem) return 0;
            if (p[2 + (size_t)len * 2] != 0 ||
                p[2 + (size_t)len * 2 + 1] != 0)
                return 0;
        }
    }
    if (count_out) *count_out = count;
    return 1;
}

char *arsc_pool_get(const uint8_t *pool, uint32_t index) {
    uint32_t count = arsc_f32(pool + 8);
    if (index >= count) return NULL;
    uint32_t flags = arsc_f32(pool + 16);
    uint32_t strs_start = arsc_f32(pool + 20);
    uint32_t hdr = arsc_f16(pool + 2);
    uint32_t off = arsc_f32(pool + hdr + index * 4);
    const uint8_t *p = pool + strs_start + off;
    if (flags & (1u << 8)) {
        /* UTF-8: one or two bytes of UTF-16 length, one or two bytes of byte
           length, the bytes themselves and a NUL. */
        if (*p & 0x80) p += 2; else p += 1;
        uint32_t blen;
        if (*p & 0x80) {
            blen = ((uint32_t)(p[0] & 0x7F) << 8) | p[1];
            p += 2;
        } else {
            blen = *p;
            p += 1;
        }
        char *s = malloc(blen + 1);
        if (!s) return NULL;
        memcpy(s, p, blen);
        s[blen] = 0;
        return s;
    }
    /* UTF-16: a 16 bit length, the code units and a NUL. */
    uint16_t len = arsc_f16(p);
    p += 2;
    char *s = malloc((size_t)len * 4 + 1);
    if (!s) return NULL;
    uint16_t units[4096];
    if (len > 4096) len = 4096;
    for (uint16_t i = 0; i < len; i++) units[i] = arsc_f16(p + i * 2);
    arsc_utf16_to_utf8(units, len, s, (size_t)len * 4 + 1);
    return s;
}

void arsc_package_name(const uint8_t *pkg, char *out, size_t out_sz) {
    uint16_t units[128];
    for (int i = 0; i < 128; i++) units[i] = arsc_f16(pkg + 12 + i * 2);
    arsc_utf16_to_utf8(units, 128, out, out_sz);
}
