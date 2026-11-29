/* ARSC mutation target, model exercises and validation. */
#define _POSIX_C_SOURCE 200809L

#include "fuzz_axml_arsc_internal.h"

#include "formats.h"

#include <stdlib.h>

/* ------------------------------------------------------------------ */
/* ARSC target                                                         */
/* ------------------------------------------------------------------ */

/* The file-based arsc_compile_toml()/arsc_dump_toml() entry points are not
 * called here: they take paths and write output files, which would put a file
 * write in the hot loop.  arsc_tr_encode() below covers the same in-memory
 * model encoder without touching the filesystem. */
static void arsc_probe(const blob *m, unsigned long long iter, int verbose) {
    static const uint32_t ids[] = {
        0x7f010000u, 0x7f010001u, 0x7f020000u, 0x7f020001u,
        0x7f020002u, 0x01010000u, 0xffffffffu, 0x00000000u
    };
    static const char *const quals[] = { "", "-fr" };
    static const char *const type_names[] = { "string", "attr", "color", "bool",
                                              "integer", "dimen" };

    arsc_ctx *ctx = arsc_parse(m->p, m->n);
    if (ctx) {
        for (uint32_t i = 0; i < 8; i++) (void)arsc_get_string(ctx, i);
        (void)arsc_get_string(ctx, 0xffffffffu);
        for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
            (void)arsc_lookup_id(ctx, ids[i]);
        (void)arsc_get_type_name(ctx, 0x7f, 1);
        (void)arsc_get_type_name(ctx, 0x7f, 2);
        (void)arsc_attr_enum(ctx, ids[0], 1);
        (void)arsc_reverse_lookup(ctx, "string", "alpha");
        if (verbose)
            fprintf(stderr, "[arsc] iter %llu: arsc_ctx accepted\n", iter);

        if ((iter % 100u) == 0u) {
            /* Encoder round trip: patch one string (only when the pool is
             * usable), rebuild, then feed the result back to both readers. */
            const char *s0 = arsc_get_string(ctx, 0);
            if (s0) (void)arsc_patch_string(ctx, 0, "fuzz-patched");
            size_t out_n = 0;
            uint8_t *out = arsc_build(ctx, &out_n);
            if (out) {
                arsc_ctx *again = arsc_parse(out, out_n);
                if (again) {
                    (void)arsc_get_string(again, 0);
                    (void)arsc_lookup_id(again, ids[2]);
                    arsc_free(again);
                }
                arsc_tr *tr = arsc_tr_open(out, out_n);
                if (tr) {
                    char *loc = arsc_tr_locales(tr);
                    free(loc);
                    arsc_tr_free(tr);
                }
                free(out);
            }
        }
        arsc_free(ctx);
    } else if (verbose) {
        fprintf(stderr, "[arsc] iter %llu: arsc_parse rejected\n", iter);
    }

    /* Second, independent reader over the same bytes. */
    arsc_tr *tr = arsc_tr_open(m->p, m->n);
    if (tr) {
        char *loc = arsc_tr_locales(tr);
        free(loc);
        for (size_t t = 0; t < sizeof(type_names) / sizeof(type_names[0]); t++) {
            for (size_t q = 0; q < sizeof(quals) / sizeof(quals[0]); q++) {
                char *d = arsc_tr_dump_of(tr, type_names[t], quals[q]);
                free(d);
            }
        }
        if ((iter % 100u) == 0u) {
            size_t out_n = 0;
            uint8_t *out = arsc_tr_encode(tr, &out_n);
            if (out) {
                arsc_ctx *again = arsc_parse(out, out_n);
                if (again) arsc_free(again);
                free(out);
            }
        }
        arsc_tr_free(tr);
    } else if (verbose) {
        fprintf(stderr, "[arsc] iter %llu: arsc_tr_open rejected\n", iter);
    }
}

int run_arsc(blob *seeds, int seed_count, const options *o,
             double deadline) {
    double start = now_sec();
    unsigned long long done = 0;
    int timed_out = 0;
    rng_t pick = { o->seed ^ UINT64_C(0x41525343) };
    if (o->verbose)
        for (int i = 0; i < seed_count; i++)
            fprintf(stderr, "[arsc] seed %d: %zu bytes\n", i, seeds[i].n);

    while (done < o->iters) {
        if (deadline > 0.0 && now_sec() >= deadline) {
            timed_out = 1;
            break;
        }
        int si = seed_count ? (int)rng_below(&pick, (uint32_t)seed_count) : 0;
        blob m = blob_from(seeds[si].p, seeds[si].n);
        rng_t r;
        r.state = o->seed ^ ((uint64_t)si * UINT64_C(0xd1b54a32d192ed03)) ^
                  (uint64_t)done;
        if (mutate(&m, &r) != 0) {
            blob_free(&m);
            die("mutation failed");
        }
        if (o->verbose)
            fprintf(stderr, "[arsc] iter %llu: seed %d, %zu -> %zu bytes\n",
                    done, si, seeds[si].n, m.n);
        arsc_probe(&m, done, o->verbose);
        blob_free(&m);
        done++;
        if (o->verbose || (done % PROGRESS_EVERY) == 0u)
            fprintf(stderr, "[arsc] %llu/%llu iterations (%.2fs)\n", done,
                    o->iters, now_sec() - start);
    }
    printf("[arsc] %llu iterations in %.3fs%s (seeds: %d)\n", done,
           now_sec() - start, timed_out ? " (time budget reached)" : "",
           seed_count);
    return 0;
}

/* ------------------------------------------------------------------ */
/* valid-seed smoke test                                               */
/* ------------------------------------------------------------------ */

int validate_arsc(const options *o) {
    blob seeds[2];
    int nseeds = 0;
    int synthetic = 0;
    if (o->input) {
        if (read_blob(o->input, &seeds[0]) != 0) return 2;
        nseeds = 1;
    } else {
        seeds[nseeds++] = build_arsc_synthetic();
        seeds[nseeds++] = build_arsc_minimal();
        synthetic = 1;
    }
    int rc = 0;
    for (int i = 0; i < nseeds; i++) {
        arsc_ctx *ctx = arsc_parse(seeds[i].p, seeds[i].n);
        if (!ctx) {
            printf("[validate] arsc[%d]: arsc_parse REJECTED (%zu bytes)\n", i,
                   seeds[i].n);
            rc = 1;
            continue;
        }
        const char *s0 = arsc_get_string(ctx, 0);
        size_t out_n = 0;
        uint8_t *out = arsc_build(ctx, &out_n);
        int rebuilt_ok = 0;
        if (out) {
            arsc_ctx *again = arsc_parse(out, out_n);
            rebuilt_ok = again != NULL;
            if (again) arsc_free(again);
            free(out);
        }
        int patched_ok = 0;
        if (s0 && arsc_patch_string(ctx, 0, "validate-patched") == 0) {
            size_t pn = 0;
            uint8_t *pout = arsc_build(ctx, &pn);
            if (pout) {
                arsc_ctx *again = arsc_parse(pout, pn);
                patched_ok = again != NULL;
                if (again) arsc_free(again);
                free(pout);
            }
        }
        arsc_tr *tr = arsc_tr_open(seeds[i].p, seeds[i].n);
        int model_ok = tr != NULL;
        if (tr) {
            char *loc = arsc_tr_locales(tr);
            char *dump = arsc_tr_dump_of(tr, "string", "");
            size_t enc_n = 0;
            uint8_t *enc = arsc_tr_encode(tr, &enc_n);
            free(enc);
            free(dump);
            free(loc);
            arsc_tr_free(tr);
        }
        printf("[validate] arsc[%d]: %zu bytes, parse=ok, string0=%s, "
               "build+reparse=%s, patched build=%s, model=%s\n",
               i, seeds[i].n, s0 ? "yes" : "no",
               rebuilt_ok ? "ok" : "failed",
               s0 ? (patched_ok ? "ok" : "failed") : "n/a",
               model_ok ? "ok" : "none");
        if (synthetic && i == 0 && !model_ok) rc = 1;
        arsc_free(ctx);
    }
    for (int i = 0; i < nseeds; i++) blob_free(&seeds[i]);
    return rc;
}
