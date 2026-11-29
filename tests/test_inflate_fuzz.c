/* Deterministic fuzz + limit tests for the hand-written RFC 1951 inflater.
 * Build with ASan/UBSan (see test_inflate_fuzz.sh). Usage:
 *   test_inflate_fuzz [iterations]   mutated/random streams
 *   test_inflate_fuzz limits         malformed corpus, cap edges, bombs
 * Every successful decode must report out_size <= the cap; no input may
 * crash, read out of bounds, or hang. */
#include "../src/formats/zip/format_zip_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t rs = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(void) {
    rs ^= rs >> 12, rs ^= rs << 25, rs ^= rs >> 27;
    return (uint32_t)((rs * 0x2545f4914f6cdd1dull) >> 32);
}

typedef struct { uint8_t *p; size_t len, cap; uint32_t acc; int n; } bw;
static void bw_put(bw *w, uint32_t v, int n) {
    for (int i = 0; i < n; i++) {
        w->acc |= ((v >> i) & 1u) << w->n;
        if (++w->n == 8) {
            if (w->len == w->cap) {
                w->cap = w->cap ? w->cap * 2 : 256;
                w->p = realloc(w->p, w->cap);
                if (!w->p) { perror("realloc"); exit(2); }
            }
            w->p[w->len++] = (uint8_t)w->acc;
            w->acc = 0;
            w->n = 0;
        }
    }
}
static void bw_huff(bw *w, uint32_t code, int n) {      /* MSB-first code */
    for (int i = n - 1; i >= 0; i--) bw_put(w, (code >> i) & 1u, 1);
}
static uint8_t *bw_done(bw *w, size_t *n) {
    if (w->n) bw_put(w, 0, 8 - w->n);
    uint8_t *p = w->p;
    *n = w->len;
    w->p = NULL;
    w->len = w->cap = 0;
    return p;
}

/* Fixed-Huffman block: literal 'A', then `matches` copies of length 258 at
 * distance 1. Expands to 1 + 258*matches bytes. */
static uint8_t *make_bomb(size_t matches, size_t *n) {
    bw w = {0};
    bw_put(&w, 1, 1); bw_put(&w, 1, 2);                 /* final, fixed */
    bw_huff(&w, 0x71, 8);                               /* literal 'A' */
    for (size_t i = 0; i < matches; i++) {
        bw_huff(&w, 0xC5, 8);                           /* len 285 -> 258 */
        bw_huff(&w, 0, 5);                              /* dist code 0 -> 1 */
    }
    bw_huff(&w, 0, 7);                                  /* EOB */
    return bw_done(&w, n);
}

static uint8_t *make_empty_fixed(size_t *n) {
    bw w = {0};
    bw_put(&w, 1, 1); bw_put(&w, 1, 2); bw_huff(&w, 0, 7);
    return bw_done(&w, n);
}

/* Two fixed blocks containing every literal 0..255 (all fixed code widths). */
static uint8_t *make_fixed_all(size_t *n) {
    bw w = {0};
    for (int blk = 0; blk < 2; blk++) {
        bw_put(&w, (uint32_t)blk, 1); bw_put(&w, 1, 2);
        for (int b = 0; b < 256; b++)
            b < 144 ? bw_huff(&w, 0x30u + (uint32_t)b, 8)
                    : bw_huff(&w, 0x190u + (uint32_t)(b - 144), 9);
        bw_huff(&w, 0, 7);
    }
    return bw_done(&w, n);
}

/* 256 one-bit codes + one 15-bit code: Kraft sum > 1. */
static uint8_t *make_oversubscribed(size_t *n) {
    bw w = {0};
    bw_put(&w, 1, 1); bw_put(&w, 2, 2);
    bw_put(&w, 0, 5); bw_put(&w, 0, 5); bw_put(&w, 15, 4);
    for (int i = 0; i < 19; i++) bw_put(&w, 5, 3);
    for (int i = 0; i < 256; i++) bw_huff(&w, 1, 5);
    bw_huff(&w, 15, 5); bw_huff(&w, 1, 5);
    return bw_done(&w, n);
}

/* Header says four code-length lengths but the stream ends mid-read. */
static uint8_t *make_truncated_cl(size_t *n) {
    bw w = {0};
    bw_put(&w, 1, 1); bw_put(&w, 2, 2);
    bw_put(&w, 0, 5); bw_put(&w, 0, 5); bw_put(&w, 0, 4);
    return bw_done(&w, n);                  /* 3 bytes: header only */
}

static uint8_t *make_stored(size_t *n, int bad_nlen) {
    bw w = {0};
    bw_put(&w, 1, 1); bw_put(&w, 0, 2); bw_put(&w, 0, 5);
    bw_put(&w, 1, 16); bw_put(&w, bad_nlen ? 0 : 0xFFFE, 16);
    bw_put(&w, 'A', 8);
    return bw_done(&w, n);
}

/* Match at distance 1 before any byte has been produced. */
static uint8_t *make_early_distance(size_t *n) {
    bw w = {0};
    bw_put(&w, 1, 1); bw_put(&w, 1, 2);
    bw_huff(&w, 1, 7); bw_huff(&w, 0, 5);               /* len 3, dist 1 */
    bw_huff(&w, 0, 7);
    return bw_done(&w, n);
}

static int decode(const uint8_t *in, size_t n, size_t cap, size_t *out_n) {
    void *p = zip_inflate_capped(in, n, cap, out_n);
    if (!p) return 0;
    if (*out_n > cap) {
        fprintf(stderr, "FAIL: output %zu exceeds cap %zu\n", *out_n, cap);
        exit(1);
    }
    free(p);
    return 1;
}

static double now_s(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void expect(int cond, const char *what) {
    if (!cond) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

static void limits(void) {
    size_t n = 0;
    uint8_t *p;

    p = make_oversubscribed(&n);
    expect(!decode(p, n, 1u << 20, &n), "over-subscribed tree accepted"); free(p);
    p = make_truncated_cl(&n);
    expect(!decode(p, n, 1u << 20, &n), "truncated header accepted"); free(p);
    p = make_stored(&n, 0);
    expect(decode(p, n, 8, &n) && n == 1, "valid stored block rejected"); free(p);
    p = make_stored(&n, 1);
    expect(!decode(p, n, 8, &n), "stored NLEN mismatch accepted"); free(p);
    p = make_early_distance(&n);
    expect(!decode(p, n, 1u << 20, &n), "early distance accepted"); free(p);

    const char *msg = "the quick brown fox jumps over the lazy dog, again";
    size_t cn = 0;
    uint8_t *dyn = zip_deflate((const uint8_t *)msg, strlen(msg), &cn);
    expect(dyn != NULL, "zip_deflate failed");
    expect(((dyn[0] >> 1) & 3) == 2, "encoder did not emit a dynamic block");
    size_t un = 0;
    expect(decode(dyn, cn, cn < 64 ? 64 : cn, &un) && un == strlen(msg),
           "valid dynamic stream rejected");
    dyn[0] = (uint8_t)((dyn[0] & ~6) | 6);              /* BTYPE=3 */
    expect(!decode(dyn, cn, 1u << 20, &un), "reserved BTYPE 3 accepted");
    free(dyn);

    p = make_empty_fixed(&n);
    expect(decode(p, n, 0, &un) && un == 0, "empty stream with cap 0"); free(p);

    p = make_fixed_all(&n);
    void *u = zip_inflate_capped(p, n, 512, &un);
    expect(u && un == 512 && ((uint8_t *)u)[0] == 0
           && ((uint8_t *)u)[255] == 255 && ((uint8_t *)u)[256] == 0
           && ((uint8_t *)u)[511] == 255, "fixed literal stream");
    free(u);
    free(p);

    /* Cap boundary on a valid ~258 KiB expansion. */
    const size_t matches = 1000;
    p = make_bomb(matches, &n);
    size_t out = 1 + 258 * matches;
    expect(decode(p, n, out, &un) && un == out, "bomb at exact cap rejected");
    expect(!decode(p, n, out - 1, &un), "bomb over cap accepted");
    free(p);

    /* 64 MiB expansion with a 1 MiB cap: must fail cleanly and fast. */
    p = make_bomb(260112, &n);
    double t0 = now_s();
    int ok = decode(p, n, 1u << 20, &un);
    double dt = now_s() - t0;
    expect(!ok, "64 MiB bomb was not capped");
    expect(dt < 5.0, "64 MiB bomb took longer than 5 s");
    printf("64 MiB bomb rejected at 1 MiB cap in %.3f s (%zu input bytes)\n",
           dt, n);
    free(p);

    /* CPU bomb: 512 KiB of empty fixed blocks (~419k tables' worth on the
     * old per-block 128 KiB memset path). Must not take seconds. */
    bw w = {0};
    size_t blocks = (512u << 10) * 8 / 10;
    for (size_t i = 0; i < blocks; i++) {
        bw_put(&w, 0, 1); bw_put(&w, 1, 2); bw_huff(&w, 0, 7);
    }
    bw_put(&w, 1, 1); bw_put(&w, 1, 2); bw_huff(&w, 0, 7);
    uint8_t *cpu = bw_done(&w, &n);
    t0 = now_s();
    ok = decode(cpu, n, 0, &un);
    dt = now_s() - t0;
    expect(ok, "empty fixed-block stream rejected");
    expect(dt < 5.0, "empty fixed-block CPU bomb took longer than 5 s");
    printf("%zu empty fixed blocks decoded in %.3f s\n", blocks + 1, dt);
    free(cpu);
}

static void fill(uint8_t *p, size_t n, int mode) {
    for (size_t i = 0; i < n; i++) p[i] = mode == 0 ? (uint8_t)rnd()
        : mode == 1 ? 0 : mode == 2 ? (uint8_t)(i & 0xff)
        : (uint8_t)("abcabcXYZ0123"[i % 13]);
}

static void fuzz(int iters) {
    uint8_t *src = malloc(8192);
    expect(src != NULL, "malloc");
    int decodes = 0;
    for (int it = 0; it < iters; it++) {
        size_t n = rnd() % 4096;
        fill(src, n, (int)(rnd() % 4));
        size_t cn = 0, un = 0;
        uint8_t *c = zip_deflate(src, n, &cn);
        expect(c != NULL, "zip_deflate failed");
        void *u = zip_inflate_capped(c, cn, n, &un);
        expect(u && un == n && memcmp(u, src, n) == 0, "valid round-trip");
        free(u);
        decodes++;
        if (n < 128) {                      /* also exercise the default API */
            u = zip_inflate(c, cn, &un);
            expect(u && un == n && memcmp(u, src, n) == 0, "zip_inflate");
            free(u);
            decodes++;
        }
        for (int m = 0; m < 6; m++) {
            size_t xn = cn;
            uint8_t *x = malloc(cn + 33);
            expect(x != NULL, "malloc");
            memcpy(x, c, cn);
            switch (rnd() % 5) {
            case 0:
                for (int k = 0, fl = 1 + (int)(rnd() % 4); k < fl; k++)
                    if (xn) x[rnd() % xn] ^= (uint8_t)(1u << (rnd() % 8));
                break;
            case 1: if (xn) xn = rnd() % xn; break;
            case 2: if (xn) x[rnd() % xn] = (uint8_t)rnd(); break;
            case 3: if (xn) x[rnd() % xn] = (uint8_t)(rnd() & 1 ? 0 : 0xff); break;
            default:
                for (int k = 0, add = (int)(rnd() % 32); k < add; k++)
                    x[xn++] = (uint8_t)rnd();
            }
            size_t cap = rnd() % (n + 65);
            u = zip_inflate_capped(x, xn, cap, &un);
            if (u) { expect(un <= cap, "capped output too large"); free(u); }
            free(x);
            decodes++;
        }
        free(c);
        size_t rn = rnd() % 2048;
        uint8_t *r = malloc(rn + 1);
        expect(r != NULL, "malloc");
        for (size_t i = 0; i < rn; i++) r[i] = (uint8_t)rnd();
        size_t rcap = rnd() % 8192;
        u = zip_inflate_capped(r, rn, rcap, &un);
        if (u) { expect(un <= rcap, "random output too large"); free(u); }
        free(r);
        decodes++;
    }
    free(src);
    printf("fuzz: %d iterations, %d decodes, no crash\n", iters, decodes);
}

int main(int argc, char **argv) {
    alarm(60);
    if (argc > 1 && strcmp(argv[1], "limits") == 0) {
        limits();
        printf("limits: all malformed/cap/bomb cases passed\n");
        return 0;
    }
    int iters = argc > 1 ? atoi(argv[1]) : 2000;
    fuzz(iters > 0 ? iters : 1);
    limits();
    printf("PASS\n");
    return 0;
}
