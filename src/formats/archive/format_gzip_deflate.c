/* Raw DEFLATE stream boundary finder.  GZIP concatenates members; the common
 * inflater does not report how many input bytes it consumed, so this compact
 * block walker finds where each deflate stream ends (RFC 1951).  It never
 * allocates and never writes output. */
#include "archive.h"

#include <string.h>

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t bitpos;
    int err;
} gz_bits;

typedef struct {
    uint16_t count[16];
    uint16_t symbol[288];
} gz_huff;

static uint32_t bits_get(gz_bits *b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        size_t byte = b->bitpos >> 3;
        if (byte >= b->size) { b->err = 1; return 0; }
        v |= (uint32_t)((b->data[byte] >> (b->bitpos & 7)) & 1) << i;
        b->bitpos++;
    }
    return v;
}

/* Canonical Huffman decode (puff-style): count[] and sorted symbol[] keep the
 * table in a few hundred bytes instead of a 128 KiB direct lookup. */
static int huff_build(gz_huff *h, const uint8_t *lens, int n) {
    memset(h->count, 0, sizeof(h->count));
    for (int i = 0; i < n; i++) {
        if (lens[i] > 15) return -1;
        h->count[lens[i]]++;
    }
    int left = 1;
    for (int len = 1; len <= 15; len++) {
        left = (left << 1) - h->count[len];
        if (left < 0) return -1;
    }
    uint16_t offs[16];
    offs[1] = 0;
    for (int len = 2; len <= 15; len++)
        offs[len] = (uint16_t)(offs[len - 1] + h->count[len - 1]);
    for (int sym = 0; sym < n; sym++)
        if (lens[sym]) h->symbol[offs[lens[sym]]++] = (uint16_t)sym;
    return 0;
}

static int huff_decode(gz_bits *b, const gz_huff *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        code |= (int)bits_get(b, 1);
        if (b->err) return -1;
        int count = h->count[len];
        if (code - first < count) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static int fixed_trees(gz_huff *lit, gz_huff *dist) {
    uint8_t ll[288], dd[32];
    for (int i = 0; i < 288; i++) ll[i] = (uint8_t)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
    memset(dd, 5, sizeof(dd));
    return huff_build(lit, ll, 288) == 0 && huff_build(dist, dd, 32) == 0 ? 0 : -1;
}

static int dynamic_trees(gz_bits *b, gz_huff *lit, gz_huff *dist) {
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    int hlit = (int)bits_get(b, 5) + 257;
    int hdist = (int)bits_get(b, 5) + 1;
    int hclen = (int)bits_get(b, 4) + 4;
    if (b->err || hlit > 288 || hdist > 32) return -1;
    uint8_t cl[19] = {0};
    for (int i = 0; i < hclen; i++) cl[order[i]] = (uint8_t)bits_get(b, 3);
    if (b->err) return -1;
    gz_huff ch;
    if (huff_build(&ch, cl, 19) != 0) return -1;
    uint8_t lens[320];
    int total = hlit + hdist;
    for (int i = 0; i < total;) {
        int sym = huff_decode(b, &ch);
        if (sym < 0) return -1;
        if (sym < 16) { lens[i++] = (uint8_t)sym; continue; }
        int rep, val;
        if (sym == 16) {
            if (i == 0) return -1;
            rep = 3 + (int)bits_get(b, 2);
            val = lens[i - 1];
        } else if (sym == 17) {
            rep = 3 + (int)bits_get(b, 3);
            val = 0;
        } else if (sym == 18) {
            rep = 11 + (int)bits_get(b, 7);
            val = 0;
        } else return -1;
        if (b->err || rep > total - i) return -1;
        while (rep--) lens[i++] = (uint8_t)val;
    }
    if (huff_build(lit, lens, hlit) != 0) return -1;
    return huff_build(dist, lens + hlit, hdist) == 0 ? 0 : -1;
}

static int skip_block(gz_bits *b) {
    int final = (int)bits_get(b, 1);
    int type = (int)bits_get(b, 2);
    if (b->err || type == 3) return -1;
    if (type == 0) {
        b->bitpos = (b->bitpos + 7) & ~(size_t)7;
        uint32_t len = bits_get(b, 16), nlen = bits_get(b, 16);
        if (b->err || (len ^ nlen) != 0xffff) return -1;
        size_t byte = b->bitpos >> 3;
        if (byte > b->size || len > b->size - byte) return -1;
        b->bitpos += (size_t)len * 8;
        return final;
    }
    gz_huff lit, dist;
    if (type == 1) {
        if (fixed_trees(&lit, &dist) != 0) return -1;
    } else if (dynamic_trees(b, &lit, &dist) != 0) {
        return -1;
    }
    static const uint8_t l_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint8_t d_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                        6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        int sym = huff_decode(b, &lit);
        if (sym < 0) return -1;
        if (sym < 256) continue;
        if (sym == 256) return final;
        if (sym > 285) return -1;
        bits_get(b, l_extra[sym - 257]);
        int dsym = huff_decode(b, &dist);
        if (dsym < 0 || dsym > 29) return -1;
        bits_get(b, d_extra[dsym]);
        if (b->err) return -1;
    }
}

int gzip_deflate_end(const uint8_t *data, size_t size, size_t *consumed) {
    if (!data || !size || !consumed) return -1;
    gz_bits b = {data, size, 0, 0};
    int final;
    do {
        final = skip_block(&b);
        if (final < 0) return -1;
    } while (!final);
    size_t bytes = (b.bitpos + 7) / 8;
    if (b.err || bytes > size) return -1;
    *consumed = bytes;
    return 0;
}
