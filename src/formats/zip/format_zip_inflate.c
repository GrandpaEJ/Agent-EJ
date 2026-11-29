#include "format_zip_internal.h"
#include <stdlib.h>
#include <string.h>

// RFC 1951 Deflate inflater.
// Uses direct lookup at exact reversed-code positions.

#define MAX_BITS 15
#define TB_SIZE (1 << MAX_BITS)
#define INITIAL_OUT 4096
/* zip_inflate() has no caller-supplied ceiling, so it gets a hard one; use
 * zip_inflate_capped() when the expected size is known (e.g. ZIP metadata). */
#ifndef ZIP_INFLATE_DEFAULT_MAX
#define ZIP_INFLATE_DEFAULT_MAX ((size_t)256 << 20)
#endif

typedef struct {
    int16_t sym;
    int16_t len;
} huff_entry_t;

#define MAX_SYMS 288
typedef struct {
    huff_entry_t table[TB_SIZE];
    uint16_t used[MAX_SYMS];
    int nused;
} huff_t;

/* Direct-lookup table. Returns -1 for lengths outside 0..15 and for
 * over-subscribed trees: with those, canonical code numbers exceed the table
 * (a malformed stream could otherwise index far past it). Incomplete trees are
 * accepted; a read of a missing code simply fails after MAX_BITS bits.
 * Tables are zeroed once and reused: clearing only previously written slots
 * keeps per-block cost O(symbols) instead of O(TB_SIZE), which stops a stream
 * of tiny blocks from burning CPU on 128 KB memsets. */
static int huff_build(huff_t *h, const int *lens, int count) {
    for (int i = 0; i < h->nused; i++) {
        h->table[h->used[i]].sym = -1;
        h->table[h->used[i]].len = 0;
    }
    h->nused = 0;
    if (count < 0 || count > MAX_SYMS) return -1;

    int bl_count[MAX_BITS + 1] = {0};
    for (int i = 0; i < count; i++) {
        if (lens[i] < 0 || lens[i] > MAX_BITS) return -1;
        if (lens[i] > 0) bl_count[lens[i]]++;
    }

    int left = 1;                         /* Kraft sum: must stay >= 0 */
    for (int b = 1; b <= MAX_BITS; b++) {
        left = (left << 1) - bl_count[b];
        if (left < 0) return -1;
    }

    int code = 0, next_code[MAX_BITS + 1] = {0};
    for (int b = 1; b <= MAX_BITS; b++) {
        code = (code + bl_count[b - 1]) << 1;
        next_code[b] = code;
    }

    for (int i = 0; i < count; i++) {
        int len = lens[i];
        if (len == 0) continue;
        int code_val = next_code[len]++;
        if (code_val >= TB_SIZE) return -1;
        h->table[code_val].sym = i;
        h->table[code_val].len = len;
        h->used[h->nused++] = (uint16_t)code_val;
    }
    return 0;
}

typedef struct {
    const uint8_t *start;
    const uint8_t *in;
    size_t in_len;
    uint8_t *out;
    size_t out_len;
    size_t out_cap;
    size_t max_out;
    int bit_buf;
    int bit_cnt;
    int fixed_hl, fixed_hd;             /* tables currently hold fixed codes */
} stream_t;

static int read_bit(stream_t *s) {
    if (s->bit_cnt == 0) {
        if ((size_t)(s->in - s->start) >= s->in_len) return -1;
        s->bit_buf = *s->in++;
        s->bit_cnt = 8;
    }
    int b = s->bit_buf & 1;
    s->bit_buf >>= 1;
    s->bit_cnt--;
    return b;
}

static int read_bits(stream_t *s, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        int b = read_bit(s);
        if (b < 0) return -1;
        v |= b << i;
    }
    return v;
}

static int read_huff(stream_t *s, huff_t *h) {
    int code = 0;
    for (int b = 1; b <= MAX_BITS; b++) {
        int bit = read_bit(s);
        if (bit < 0) return -1;
        code = (code << 1) | bit;
        if (h->table[code].len == b)
            return h->table[code].sym;
    }
    return -1;
}

static int write_byte(stream_t *s, uint8_t b) {
    if (s->out_len >= s->out_cap) {
        size_t ncap = s->out_cap;
        if (ncap > (size_t)-1 / 2) ncap = s->max_out;
        else ncap = ncap ? ncap * 2 : INITIAL_OUT;
        if (ncap > s->max_out) ncap = s->max_out;
        if (ncap <= s->out_len) return -1;          /* output cap reached */
        uint8_t *p = realloc(s->out, ncap);
        if (!p) return -1;
        s->out = p;
        s->out_cap = ncap;
    }
    s->out[s->out_len++] = b;
    return 0;
}

static int decode_lz(stream_t *s, int len, int dist) {
    if (dist <= 0 || (size_t)dist > s->out_len) return -1;
    for (int i = 0; i < len; i++) {
        uint8_t b = s->out[s->out_len - (size_t)dist];
        if (write_byte(s, b) < 0) return -1;
    }
    return 0;
}

static const int len_base[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const int len_extra[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const int dst_base[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const int dst_extra[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static const int fixed_dst[32] = {
    5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
    5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5
};

static int inflate_block(stream_t *s, huff_t *hl, huff_t *hd) {
    int final = read_bit(s);
    int type = read_bits(s, 2);
    if (final < 0 || type < 0 || type == 3) return -1;

    if (type == 0) {
        s->bit_cnt = 0;
        if (s->in_len - (size_t)(s->in - s->start) < 4) return -1;
        int len = s->in[0] | (s->in[1] << 8);
        int nlen = s->in[2] | (s->in[3] << 8);
        if (nlen != (len ^ 0xFFFF)) return -1;
        s->in += 4;
        if ((size_t)len > s->in_len - (size_t)(s->in - s->start)) return -1;
        for (int i = 0; i < len; i++)
            if (write_byte(s, s->in[i]) < 0) return -1;
        s->in += len;
        return final;
    }

    if (type == 1) {
        /* RFC 1951 3.2.6. Built from the spec's ranges: the old literal
         * table had only 256 initializers (80 nines instead of 112, the
         * 7-bit codes at 224..247), so every fixed-Huffman entry — what
         * deflate picks for small files — failed and was silently dropped. */
        if (!s->fixed_hl) {
            int fixed_lit[288];
            for (int i = 0; i < 288; i++)
                fixed_lit[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            if (huff_build(hl, fixed_lit, 288) < 0) return -1;
            s->fixed_hl = 1;
        }
        if (!s->fixed_hd) {
            if (huff_build(hd, fixed_dst, 32) < 0) return -1;
            s->fixed_hd = 1;
        }
    } else {
        int nl = read_bits(s, 5);
        int nd = read_bits(s, 5);
        int nc = read_bits(s, 4);
        if (nl < 0 || nd < 0 || nc < 0) return -1;
        nl += 257;
        nd += 1;
        nc += 4;
        static const int cl_order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
        int cl_lens[19] = {0};
        for (int i = 0; i < nc; i++)
            if ((cl_lens[cl_order[i]] = read_bits(s, 3)) < 0) return -1;

        /* The code-length tree is dead once the lengths are read, so the
         * distance tree reuses its table (keeps zip_inflate's stack at two
         * 128 KiB tables instead of three). */
        if (huff_build(hd, cl_lens, 19) < 0) return -1;

        int lens[320], li = 0;
        while (li < nl + nd) {
            int sym = read_huff(s, hd);
            if (sym < 0) return -1;
            if (sym < 16) { lens[li++] = sym; continue; }
            int e = read_bits(s, sym == 16 ? 2 : sym == 17 ? 3 : 7);
            if (e < 0) return -1;
            int rep = e + (sym == 16 || sym == 17 ? 3 : 11);
            if (rep > nl + nd - li) return -1;
            int val = sym == 16 ? (li ? lens[li - 1] : -1) : 0;
            if (val < 0) return -1;         /* repeat with no previous length */
            for (int j = 0; j < rep; j++) lens[li++] = val;
        }
        if (huff_build(hl, lens, nl) < 0) return -1;
        if (huff_build(hd, lens + nl, nd) < 0) return -1;
        s->fixed_hl = s->fixed_hd = 0;
    }

    for (;;) {
        int sym = read_huff(s, hl);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (write_byte(s, (uint8_t)sym) < 0) return -1;
        } else if (sym == 256) {
            return final;
        } else {
            int idx = sym - 257;
            if (idx >= 29) return -1;
            int e = read_bits(s, len_extra[idx]);
            if (e < 0) return -1;
            int len = len_base[idx] + e;
            int dsym = read_huff(s, hd);
            if (dsym < 0 || dsym >= 30) return -1;
            e = read_bits(s, dst_extra[dsym]);
            if (e < 0) return -1;
            int dist = dst_base[dsym] + e;
            if (decode_lz(s, len, dist) < 0) return -1;
        }
    }
}

/* Inflate with a hard maximum output size. Returns NULL (and *out_size = 0)
 * on malformed input, OOM, or when the stream would exceed max_out. */
void *zip_inflate_capped(const uint8_t *in, size_t in_len, size_t max_out,
                         size_t *out_size) {
    stream_t s;
    huff_t hl, hd;
    if (!out_size) return NULL;
    *out_size = 0;
    if (!in || !in_len) return NULL;
    memset(&s, 0, sizeof(s));
    memset(&hl, 0, sizeof(hl));
    memset(&hd, 0, sizeof(hd));
    s.start = in;
    s.in = in;
    s.in_len = in_len;
    s.out_cap = max_out < INITIAL_OUT ? max_out : INITIAL_OUT;
    s.max_out = max_out;
    s.out = malloc(s.out_cap ? s.out_cap : 1);
    if (!s.out) return NULL;

    for (;;) {
        int final = inflate_block(&s, &hl, &hd);
        if (final < 0) { free(s.out); return NULL; }
        if (final) break;
    }

    *out_size = s.out_len;
    return s.out;
}

void *zip_inflate(const uint8_t *in, size_t in_len, size_t *out_size) {
    return zip_inflate_capped(in, in_len, ZIP_INFLATE_DEFAULT_MAX, out_size);
}
