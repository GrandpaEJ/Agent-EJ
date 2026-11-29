/* Deterministic PRNG, blob helpers, file input and mutations for the
 * AXML/ARSC fuzz harness.  The splitmix64 stream and mutation distribution
 * are unchanged. */
#define _POSIX_C_SOURCE 200809L

#include "fuzz_axml_arsc_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* deterministic PRNG (splitmix64)                                     */
/* ------------------------------------------------------------------ */

uint64_t rng_u64(rng_t *r) {
    uint64_t z = (r->state += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

uint32_t rng_below(rng_t *r, uint32_t n) {
    return n ? (uint32_t)(rng_u64(r) % n) : 0;
}

/* ------------------------------------------------------------------ */
/* blobs and file input                                                */
/* ------------------------------------------------------------------ */

blob blob_from(const uint8_t *p, size_t n) {
    blob b;
    if (n > MAX_INPUT) {
        fprintf(stderr, "fuzz_axml_arsc: warning: seed truncated to 8 MiB\n");
        n = MAX_INPUT;
    }
    b.n = n;
    b.p = xmalloc(n);
    if (n) memcpy(b.p, p, n);
    return b;
}

void blob_free(blob *b) {
    free(b->p);
    b->p = NULL;
    b->n = 0;
}

int blob_resize(blob *b, size_t n) {
    if (n > MAX_INPUT) return -1;
    b->p = xrealloc(b->p, n);
    b->n = n;
    return 0;
}

int read_blob(const char *path, blob *out) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "fuzz_axml_arsc: cannot open %s: %s\n", path,
                strerror(errno));
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long len = ftell(f);
    if (len < 0) {
        fclose(f);
        return -1;
    }
    rewind(f);
    size_t n = (size_t)len;
    if (n > MAX_INPUT) {
        fprintf(stderr, "fuzz_axml_arsc: warning: %s is %zu bytes, using 8 MiB\n",
                path, n);
        n = MAX_INPUT;
    }
    out->p = xmalloc(n);
    out->n = fread(out->p, 1, n, f);
    if (out->n != n) {
        fprintf(stderr, "fuzz_axml_arsc: short read from %s\n", path);
        fclose(f);
        blob_free(out);
        return -1;
    }
    fclose(f);
    return 0;
}

/* ------------------------------------------------------------------ */
/* mutation                                                            */
/* ------------------------------------------------------------------ */

static int insert_range(blob *b, size_t at, const uint8_t *src, size_t len) {
    size_t old_n = b->n;
    if (at > old_n) at = old_n;
    if (len > MAX_INPUT - old_n) len = MAX_INPUT - old_n;
    if (len == 0) return 0;
    if (blob_resize(b, old_n + len) != 0) return -1;
    memmove(b->p + at + len, b->p + at, old_n - at);
    if (src) memcpy(b->p + at, src, len);
    return 0;
}

int mutate(blob *b, rng_t *r) {
    int ops = 1 + (int)rng_below(r, 8);
    for (int k = 0; k < ops; k++) {
        int op = (int)rng_below(r, 9);
        if (b->n == 0 && op != 5) {
            /* Only "extend" can make progress on an empty image. */
            op = 5;
        }
        switch (op) {
        case 0: { /* bit flip */
            size_t at = rng_below(r, (uint32_t)b->n);
            b->p[at] ^= (uint8_t)(1u << rng_below(r, 8));
            break;
        }
        case 1: { /* byte set */
            size_t at = rng_below(r, (uint32_t)b->n);
            b->p[at] = (uint8_t)rng_u64(r);
            break;
        }
        case 2: { /* swap two adjacent bytes (16 bit) */
            if (b->n < 2) break;
            size_t at = rng_below(r, (uint32_t)(b->n - 1));
            uint8_t t = b->p[at];
            b->p[at] = b->p[at + 1];
            b->p[at + 1] = t;
            break;
        }
        case 3: { /* reverse a 32 bit word */
            if (b->n < 4) break;
            size_t at = rng_below(r, (uint32_t)(b->n - 3));
            uint8_t t0 = b->p[at], t1 = b->p[at + 1];
            b->p[at] = b->p[at + 3];
            b->p[at + 3] = t0;
            b->p[at + 1] = b->p[at + 2];
            b->p[at + 2] = t1;
            break;
        }
        case 4: { /* truncate to a random prefix */
            size_t n = rng_below(r, (uint32_t)(b->n + 1));
            if (blob_resize(b, n) != 0) return -1;
            break;
        }
        case 5: { /* extend with random bytes */
            size_t add = 1 + rng_below(r, 64);
            size_t old = b->n;
            if (add > MAX_INPUT - old) add = MAX_INPUT - old;
            if (add == 0) break;
            if (blob_resize(b, old + add) != 0) return -1;
            for (size_t i = 0; i < add; i++)
                b->p[old + i] = (uint8_t)rng_u64(r);
            break;
        }
        case 6: { /* duplicate a range */
            if (b->n == 0) break;
            size_t src = rng_below(r, (uint32_t)b->n);
            size_t len = 1 + rng_below(r, 64);
            if (len > b->n - src) len = b->n - src;
            uint8_t *tmp = xmalloc(len);
            memcpy(tmp, b->p + src, len);
            size_t dst = rng_below(r, (uint32_t)(b->n + 1));
            int rc = insert_range(b, dst, tmp, len);
            free(tmp);
            if (rc != 0) return -1;
            break;
        }
        case 7: { /* delete a range */
            if (b->n == 0) break;
            size_t at = rng_below(r, (uint32_t)b->n);
            size_t len = 1 + rng_below(r, 64);
            if (len > b->n - at) len = b->n - at;
            memmove(b->p + at, b->p + at + len, b->n - at - len);
            if (blob_resize(b, b->n - len) != 0) return -1;
            break;
        }
        case 8: { /* splice: copy an interior range somewhere else */
            if (b->n == 0) break;
            size_t src = rng_below(r, (uint32_t)b->n);
            size_t len = 1 + rng_below(r, 64);
            if (len > b->n - src) len = b->n - src;
            uint8_t *tmp = xmalloc(len);
            memcpy(tmp, b->p + src, len);
            size_t dst = rng_below(r, (uint32_t)(b->n + 1));
            int rc = insert_range(b, dst, tmp, len);
            free(tmp);
            if (rc != 0) return -1;
            break;
        }
        default:
            break;
        }
    }
    return 0;
}
