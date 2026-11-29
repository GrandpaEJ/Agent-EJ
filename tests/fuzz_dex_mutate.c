/* Deterministic PRNG, synthetic seed, file input and mutations for fuzz_dex.
 * The mutation distribution and limits are unchanged from the original
 * single-file harness. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fuzz_dex_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* ---- deterministic PRNG ------------------------------------------------- */

static uint64_t rng_next(void) {
    uint64_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    g_rng = x;
    return x;
}

static uint32_t rng_below(uint32_t n) {
    if (n == 0) return 0;
    return (uint32_t)(rng_next() % (uint64_t)n);
}

static void fill_random(uint8_t *p, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint64_t v = rng_next();
        for (int k = 0; k < 8 && i < n; k++, i++)
            p[i] = (uint8_t)(v >> (8 * k));
    }
}

/* ---- small synthetic DEX ------------------------------------------------ */

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* A valid 0x98-byte DEX with two strings and one type; no classes or code.
 * It gives the fuzzer a structurally valid fallback when no real DEX is
 * available and a second splice source when one is. */
size_t build_synthetic(uint8_t *b, size_t cap) {
    if (!b || cap < 0x98) return 0;
    memset(b, 0, 0x98);
    memcpy(b, "dex\n035", 8);
    wr32(b + 0x20, 0x98);       /* file_size */
    wr32(b + 0x24, 0x70);       /* header_size */
    wr32(b + 0x28, 0x12345678); /* endian_tag */
    wr32(b + 0x34, 0x94);       /* map_off */
    wr32(b + 0x38, 2);          /* string_ids_size */
    wr32(b + 0x3c, 0x70);       /* string_ids_off */
    wr32(b + 0x40, 1);          /* type_ids_size */
    wr32(b + 0x44, 0x90);       /* type_ids_off */
    wr32(b + 0x68, 0x28);       /* data_size */
    wr32(b + 0x6c, 0x70);       /* data_off */

    wr32(b + 0x70, 0x78);       /* string[0] */
    wr32(b + 0x74, 0x8b);       /* string[1] */

    size_t p = 0x78;
    b[p++] = 0x11;              /* UTF-16 length of "Lcom/example/Foo;" */
    memcpy(b + p, "Lcom/example/Foo;", 17);
    p += 17;
    b[p++] = 0;
    b[p++] = 0x01;              /* UTF-16 length of "a" */
    b[p++] = 'a';
    b[p++] = 0;

    wr32(b + 0x90, 0);          /* type 0 -> string 0 */
    wr32(b + 0x94, 0);          /* empty map_list */
    return 0x98;
}

/* ---- file input --------------------------------------------------------- */

uint8_t *read_bytes(const char *path, size_t *out_len, int truncate,
                    int *out_err) {
    *out_len = 0;
    *out_err = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        *out_err = errno ? errno : EIO;
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        *out_err = errno ? errno : EIO;
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        *out_err = errno ? errno : EIO;
        fclose(f);
        return NULL;
    }
    size_t want = (size_t)sz;
    if (want > MAX_DEX_BYTES) {
        if (!truncate) {
            *out_err = EFBIG;
            fclose(f);
            return NULL;
        }
        want = MAX_DEX_BYTES;
    }
    uint8_t *p = malloc(want ? want : 1);
    if (!p) {
        *out_err = ENOMEM;
        fclose(f);
        return NULL;
    }
    size_t got = fread(p, 1, want, f);
    int close_rc = fclose(f);
    if (got != want || close_rc != 0) {
        *out_err = EIO;
        free(p);
        return NULL;
    }
    *out_len = want;
    return p;
}

/* ---- mutations ---------------------------------------------------------- */

void mutate(uint8_t *buf, size_t *lenp, size_t cap) {
    size_t n = *lenp;
    int ops = 1 + (int)rng_below(8);
    for (int op = 0; op < ops; op++) {
        switch (rng_below(8)) {
        case 0: /* flip one bit */
            if (n) buf[rng_below((uint32_t)n)] ^= (uint8_t)(1u << rng_below(8));
            break;
        case 1: { /* overwrite one byte, biased to 0/0xff/0x7f */
            if (!n) break;
            uint32_t pick = rng_below(4);
            uint8_t v = pick == 0 ? 0x00 : pick == 1 ? 0xff
                      : pick == 2 ? 0x7f : (uint8_t)rng_next();
            buf[rng_below((uint32_t)n)] = v;
            break;
        }
        case 2: /* 16-bit endian flip */
            if (n >= 2) {
                uint32_t p = rng_below((uint32_t)(n - 1));
                uint8_t t = buf[p];
                buf[p] = buf[p + 1];
                buf[p + 1] = t;
            }
            break;
        case 3: /* 32-bit endian flip */
            if (n >= 4) {
                uint32_t p = rng_below((uint32_t)(n - 3));
                uint8_t t = buf[p];
                buf[p] = buf[p + 3];
                buf[p + 3] = t;
                t = buf[p + 1];
                buf[p + 1] = buf[p + 2];
                buf[p + 2] = t;
            }
            break;
        case 4: /* truncate */
            n = rng_below((uint32_t)n + 1);
            break;
        case 5: { /* extend with random bytes, at most 1 MiB at a time */
            uint32_t add = 1 + rng_below(MAX_EXTEND);
            if ((size_t)add > cap - n) add = (uint32_t)(cap - n);
            if (add) {
                fill_random(buf + n, add);
                n += add;
            }
            break;
        }
        case 6: { /* duplicate a small range */
            if (!n) break;
            uint32_t p = rng_below((uint32_t)n);
            size_t max = n - p;
            if (max > SMALL_RANGE) max = SMALL_RANGE;
            size_t r = 1 + rng_below((uint32_t)max);
            if (r > cap - n) r = cap - n;
            if (r) {
                memmove(buf + p + r, buf + p, n - p);
                memcpy(buf + p, buf + p + r, r);
                n += r;
            }
            break;
        }
        case 7: { /* delete a small range, or splice from the second seed */
            if (!n) break;
            if (g_seed2_len == 0 || rng_below(2) == 0) {
                uint32_t p = rng_below((uint32_t)n);
                size_t max = n - p;
                if (max > SMALL_RANGE) max = SMALL_RANGE;
                size_t r = 1 + rng_below((uint32_t)max);
                memmove(buf + p, buf + p + r, n - p - r);
                n -= r;
            } else {
                uint32_t src = rng_below((uint32_t)g_seed2_len);
                size_t max = g_seed2_len - src;
                if (max > SMALL_RANGE) max = SMALL_RANGE;
                size_t r = 1 + rng_below((uint32_t)max);
                uint32_t dst = rng_below((uint32_t)n);
                if (r > n - dst) r = n - dst;
                memcpy(buf + dst, g_seed2 + src, r);
            }
            break;
        }
        default:
            break;
        }
    }
    *lenp = n;
}
