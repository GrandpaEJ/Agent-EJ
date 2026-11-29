/* AXML seed construction, mutation target, truncation sweep and validation. */
#define _POSIX_C_SOURCE 200809L

#include "fuzz_axml_arsc_internal.h"

#include "formats.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static const char axml_seed_xml[] =
    "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\" "
    "package=\"a.b\"><application android:label=\"x\">"
    "<activity android:name=\".M\"/></application></manifest>";

/* 84 bytes: root, one-string UTF-16 pool and an empty START_ELEMENT.  Used
 * when axml_assemble_text() cannot produce a seed. */
static const uint8_t axml_min_seed[] = {
    0x03, 0x00, 0x08, 0x00, 0x54, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x1c, 0x00, 0x28, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x01, 0x10, 0x00, 0x24, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
    0x14, 0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00
};

/* Return a validated AXML seed (assembly preferred, hand-built fallback). */
blob build_axml_seed(void) {
    size_t n = 0;
    uint8_t *p = axml_assemble_text(axml_seed_xml, NULL, &n);
    if (p && n) {
        axml_ctx *ctx = axml_parse(p, n);
        if (ctx) {
            axml_free(ctx);
            blob b;
            b.p = p;
            b.n = n;
            return b;
        }
        fprintf(stderr,
                "fuzz_axml_arsc: warning: assembled AXML does not parse, "
                "using built-in fallback\n");
        free(p);
    } else {
        fprintf(stderr,
                "fuzz_axml_arsc: warning: axml_assemble_text failed (%s), "
                "using built-in fallback\n",
                axml_assemble_error()[0] ? axml_assemble_error() : "no detail");
        free(p);
    }
    return blob_from(axml_min_seed, sizeof(axml_min_seed));
}

/* ------------------------------------------------------------------ */
/* AXML target                                                         */
/* ------------------------------------------------------------------ */

static void axml_one(const blob *in, uint64_t seed, unsigned long long iter,
                     int verbose) {
    blob m = blob_from(in->p, in->n);
    /* Derive a per-iteration mutation stream from the seed and iteration so a
     * crash can be replayed with --iters iter+1.  This keeps the two targets
     * independent. */
    rng_t r;
    r.state = seed ^ UINT64_C(0x41584d4c) ^
              ((uint64_t)iter * UINT64_C(0x9e3779b97f4a7c15));
    if (mutate(&m, &r) != 0) {
        blob_free(&m);
        die("mutation failed");
    }
    if (verbose)
        fprintf(stderr, "[axml] iter %llu: %zu -> %zu bytes\n", iter,
                in->n, m.n);

    axml_ctx *ctx = axml_parse(m.p, m.n);
    if (ctx) {
        char *xml = axml_get_xml(ctx);
        /* Every ~100 iterations exercise the encoder on parser output. */
        if (xml && (iter % 100u) == 0u) {
            size_t out_n = 0;
            uint8_t *out = axml_assemble_text(xml, NULL, &out_n);
            free(out);
        }
        axml_free(ctx); /* also frees the axml_get_xml() buffer */
    }
    blob_free(&m);
}

int run_axml(const blob *seed, const options *o, double deadline) {
    double start = now_sec();
    unsigned long long done = 0;
    int timed_out = 0;
    if (o->verbose)
        fprintf(stderr, "[axml] seed: %zu bytes, seed=%" PRIu64 "\n",
                seed->n, o->seed);

    while (done < o->iters) {
        if (deadline > 0.0 && now_sec() >= deadline) {
            timed_out = 1;
            break;
        }
        axml_one(seed, o->seed, done, o->verbose);
        done++;
        if (o->verbose || (done % PROGRESS_EVERY) == 0u)
            fprintf(stderr, "[axml] %llu/%llu iterations (%.2fs)\n", done,
                    o->iters, now_sec() - start);
    }
    printf("[axml] %llu iterations in %.3fs%s\n", done, now_sec() - start,
           timed_out ? " (time budget reached)" : "");
    return 0;
}

/* Parse every prefix of the seed; a crash here is a real parser bug. */
int sweep_axml(const blob *seed) {
    double start = now_sec();
    for (size_t n = 0; n <= seed->n; n++) {
        axml_ctx *ctx = axml_parse(seed->p, n);
        if (ctx) {
            (void)axml_get_xml(ctx);
            axml_free(ctx);
        }
    }
    printf("[axml] truncation sweep: %zu lengths in %.3fs\n", seed->n + 1,
           now_sec() - start);
    return 0;
}

/* ------------------------------------------------------------------ */
/* valid-seed smoke test                                               */
/* ------------------------------------------------------------------ */

int validate_axml(const options *o) {
    blob seed;
    if (o->input) {
        if (read_blob(o->input, &seed) != 0) return 2;
    } else {
        seed = build_axml_seed();
    }
    axml_ctx *ctx = axml_parse(seed.p, seed.n);
    if (!ctx) {
        printf("[validate] axml: REJECTED (%zu bytes)\n", seed.n);
        blob_free(&seed);
        return 1;
    }
    char *xml = axml_get_xml(ctx);
    printf("[validate] axml: accepted (%zu bytes, xml %zu bytes)\n", seed.n,
           xml ? strlen(xml) : 0);
    axml_free(ctx);
    blob_free(&seed);
    return 0;
}
