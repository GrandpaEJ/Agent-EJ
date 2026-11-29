/*
 * Deterministic ASan/UBSan fuzzer for the native AXML and resources.arsc
 * readers/writers.
 *
 * The harness is self contained: it builds its own AXML seed with
 * axml_assemble_text(), builds a small synthetic resources.arsc byte by byte,
 * and mutates either image with a seeded PRNG.  No network, no subprocesses.
 *
 * Usage:
 *   fuzz_axml_arsc [--kind axml|arsc|both] [--seed N] [--iters N]
 *                  [--time SEC] [--input FILE] [--verbose]
 *                  [--sweep-truncate] [--validate]
 *                  [--repro axml|arsc|arsc-model]
 *
 * The extra modes are diagnostics:
 *   --sweep-truncate   parse every prefix of the AXML seed (0..size)
 *   --validate         parse/rebuild each seed once and report acceptance
 *   --repro NAME       run one of the minimal reproducers embedded in
 *                      fuzz_axml_arsc_repro.c (axml, axml-chunk, arsc,
 *                      arsc-pool, arsc-global, arsc-model).
 *
 * KNOWN BUGS (found by this harness; kept as reproducers, not fixed here)
 *   1. AXML string pool offset table is read without a bounds check:
 *        src/android/axml/format_axml_strings.c:107  (r32 of data+28+i*4)
 *      Triggered by --repro axml (36 byte image).
 *   1b. AXML namespace/element/text chunks are read as 24/28 byte payloads
 *      after only checking chunk_size >= 8:
 *        src/android/axml/format_axml_parse.c:122/131/141/149
 *      Triggered by --repro axml-chunk (16 byte image).
 *   2. resources.arsc package header fields are read before checking that the
 *      package chunk is at least 268/288 bytes:
 *        src/android/arsc/format_arsc_parse.c:66  (data[off+8])
 *      Triggered by --repro arsc (20 byte image).
 *   2b. resources.arsc string pool header fields are read from a chunk that
 *      only needs to be 8 bytes:
 *        src/android/arsc/format_arsc_parse.c:56  (string_count at off+8)
 *      Triggered by --repro arsc-pool (20 byte image).
 *   3. The model loader trusts a string pool's internal count/offsets:
 *        src/android/arsc/format_arsc_pool.c:12/17/33
 *        called from src/android/arsc/format_arsc_load.c:78 (type pool),
 *        :88 (key pool) and :171 (global pool)
 *      Triggered by --repro arsc-global (40 byte image, global pool) and
 *      --repro arsc-model (328 byte image, type pool).
 * See tests/test_axml_arsc_fuzz.sh for the exact commands.
 */
#define _POSIX_C_SOURCE 200809L

#include "fuzz_axml_arsc_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

void die(const char *fmt, ...) {
    va_list ap;
    fprintf(stderr, "fuzz_axml_arsc: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(2);
}

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) die("out of memory (%zu bytes)", n);
    return p;
}

void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) die("out of memory (%zu bytes)", n);
    return q;
}

double now_sec(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void usage(FILE *f) {
    fprintf(f,
            "usage: fuzz_axml_arsc [--kind axml|arsc|both] [--seed N]\n"
            "                      [--iters N] [--time SEC] [--input FILE]\n"
            "                      [--verbose] [--sweep-truncate] [--validate]\n"
            "                      [--repro axml|axml-chunk|arsc|arsc-pool|\n"
            "                              arsc-global|arsc-model]\n");
}

static int parse_u64(const char *s, uint64_t *out) {
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 0);
    if (errno != 0 || !end || *end != '\0' || end == s)
        return -1;
    *out = (uint64_t)v;
    return 0;
}

static int parse_double(const char *s, double *out) {
    char *end = NULL;
    errno = 0;
    double v = strtod(s, &end);
    if (errno != 0 || !end || *end != '\0' || end == s || v < 0.0)
        return -1;
    *out = v;
    return 0;
}

static int parse_args(int argc, char **argv, options *o) {
    memset(o, 0, sizeof(*o));
    o->kind_axml = 1;
    o->kind_arsc = 1;
    o->seed = 1;
    o->iters = 500;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--kind") == 0) {
            if (++i >= argc) return -1;
            if (strcmp(argv[i], "axml") == 0) {
                o->kind_axml = 1;
                o->kind_arsc = 0;
            } else if (strcmp(argv[i], "arsc") == 0) {
                o->kind_axml = 0;
                o->kind_arsc = 1;
            } else if (strcmp(argv[i], "both") == 0) {
                o->kind_axml = 1;
                o->kind_arsc = 1;
            } else {
                return -1;
            }
        } else if (strcmp(a, "--seed") == 0) {
            if (++i >= argc || parse_u64(argv[i], &o->seed) != 0)
                return -1;
        } else if (strcmp(a, "--iters") == 0) {
            uint64_t v = 0;
            if (++i >= argc || parse_u64(argv[i], &v) != 0)
                return -1;
            o->iters = (unsigned long long)v;
        } else if (strcmp(a, "--time") == 0) {
            if (++i >= argc || parse_double(argv[i], &o->time_limit) != 0)
                return -1;
        } else if (strcmp(a, "--input") == 0) {
            if (++i >= argc) return -1;
            o->input = argv[i];
        } else if (strcmp(a, "--verbose") == 0) {
            o->verbose = 1;
        } else if (strcmp(a, "--sweep-truncate") == 0) {
            o->sweep_truncate = 1;
        } else if (strcmp(a, "--validate") == 0) {
            o->validate = 1;
        } else if (strcmp(a, "--repro") == 0) {
            if (++i >= argc) return -1;
            o->repro = argv[i];
        } else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage(stdout);
            exit(0);
        } else {
            return -1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* valid-seed smoke test                                               */
/* ------------------------------------------------------------------ */

static int run_validate(const options *o) {
    int rc = 0;
    if (o->kind_axml && validate_axml(o) != 0) rc = 1;
    if (o->kind_arsc && validate_arsc(o) != 0) rc = 1;
    printf("[validate] %s\n", rc == 0 ? "ok" : "FAIL");
    return rc;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    options o;
    if (parse_args(argc, argv, &o) != 0) {
        usage(stderr);
        return 2;
    }
    if ((o.sweep_truncate || o.validate) && o.repro) {
        die("--sweep-truncate/--validate and --repro are exclusive");
    }
    if (o.repro) {
        run_repro(o.repro);
        return 0;
    }
    if (!o.kind_axml && !o.kind_arsc) {
        die("no target selected");
    }
    if (o.validate) return run_validate(&o);

    double start = now_sec();
    double deadline = o.time_limit > 0.0 ? start + o.time_limit : 0.0;

    if (o.kind_axml) {
        blob seed;
        if (o.input) {
            if (read_blob(o.input, &seed) != 0) return 2;
        } else {
            seed = build_axml_seed();
        }
        if (o.sweep_truncate) {
            int rc = sweep_axml(&seed);
            blob_free(&seed);
            return rc;
        }
        int rc = run_axml(&seed, &o, deadline);
        blob_free(&seed);
        if (rc != 0) return rc;
    }

    if (o.kind_arsc) {
        blob seeds[2];
        int nseeds = 0;
        if (o.input) {
            if (read_blob(o.input, &seeds[0]) != 0) return 2;
            nseeds = 1;
        } else {
            seeds[nseeds++] = build_arsc_synthetic();
            seeds[nseeds++] = build_arsc_minimal();
        }
        int rc = run_arsc(seeds, nseeds, &o, deadline);
        for (int i = 0; i < nseeds; i++) blob_free(&seeds[i]);
        if (rc != 0) return rc;
    }

    printf("[fuzz_axml_arsc] done in %.3fs (seed=%" PRIu64 ")\n",
           now_sec() - start, o.seed);
    return 0;
}
