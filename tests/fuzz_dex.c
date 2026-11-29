/* Deterministic, dependency-free robustness fuzzer for the native DEX reader
 * (src/android/dex/) and the analysis layer declared in include/dex_analysis.h.
 *
 * Build with ASan/UBSan; see tests/test_dex_fuzz.sh.  Usage:
 *
 *   fuzz_dex [--seed N] [--iters N] [--time SEC] [--input FILE]
 *            [--corpus DIR] [--dump-iter N PATH] [--verbose] [--repro]
 *
 * Every mutation is tried in a forked child, so a bug in one input is
 * reported and the campaign continues instead of aborting at the first
 * finding.  A child that exits non-zero, dies from a signal, or trips a
 * sanitizer is a finding; the campaign then exits non-zero (contract:
 * malformed input may be rejected with NULL/0/-1, but must not crash or
 * leak).
 *
 * The harness is deterministic for a given --seed, --input and iteration
 * sequence: mutations use a local xorshift64 state and never read the clock
 * or addresses for decisions.  --time only stops the campaign cleanly.
 *
 * The images in fuzz_dex_known.c are regression reproducers for crashes this
 * harness found before a bounds guard was added to the tree.  The pre-guard
 * parser trusted the string_ids table before checking it, so a 0x70-byte
 * header with string_ids_size=1 and string_ids_off past EOF dereferenced a
 * NULL ctx->string_ids in parse_dex_strings (originally
 * format_dex_parse.c:49).  dex_guard_image() now rejects these images without
 * touching the bad tables; --repro verifies that they stay rejected. */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fuzz_dex_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef MAP_ANONYMOUS
#ifdef MAP_ANON
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

static void cleanup(void) {
    for (int i = 0; i < g_nfindings; i++) free(g_findings[i].best);
    g_nfindings = 0;
    if (g_seed) free(g_seed);
    g_seed = NULL;
    free(g_buf);
    g_buf = NULL;
    if (g_shared) {
        munmap(g_shared, sizeof(*g_shared));
        g_shared = NULL;
    }
    if (g_err_file) {
        fclose(g_err_file);
        g_err_file = NULL;
        g_err_fd = -1;
    }
}

void fuzz_die(const char *msg) {
    fprintf(stderr, "fuzz_dex: %s\n", msg);
    cleanup();
    exit(2);
}

static void usage(FILE *out) {
    fprintf(out,
        "usage: fuzz_dex [--seed N] [--iters N] [--time SEC] [--input FILE]\n"
        "                [--corpus DIR] [--verbose] [--repro]\n"
        "  --seed N      PRNG seed (default 1; 0 is mapped to 1)\n"
        "  --iters N     number of mutations (default 2000)\n"
        "  --time SEC    monotonic time budget (default 20; 0 = unlimited)\n"
        "  --input FILE  seed DEX (default: built-in tiny valid DEX)\n"
        "  --corpus DIR  run every regular file in DIR once, then exit\n"
        "  --dump-iter N PATH  write the mutated iteration N image to PATH\n"
        "  --verbose     print per-iteration/API results\n"
        "  --repro       run the embedded minimal crash reproducer\n");
}

static unsigned long long parse_u64(const char *s, const char *what) {
    errno = 0;
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 0);
    if (errno != 0 || end == s || !end || *end != '\0') {
        fprintf(stderr, "fuzz_dex: bad %s: %s\n", what, s);
        exit(2);
    }
    return v;
}

static long parse_long(const char *s, const char *what) {
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || !end || *end != '\0' || v < 0) {
        fprintf(stderr, "fuzz_dex: bad %s: %s\n", what, s);
        exit(2);
    }
    return v;
}

static double parse_double(const char *s, const char *what) {
    errno = 0;
    char *end = NULL;
    double v = strtod(s, &end);
    if (errno != 0 || end == s || !end || *end != '\0' || v < 0.0) {
        fprintf(stderr, "fuzz_dex: bad %s: %s\n", what, s);
        exit(2);
    }
    return v;
}

int main(int argc, char **argv) {
    unsigned long long seed = 1;
    long iters = 2000;
    double budget = 20.0;
    const char *input = NULL;
    const char *corpus = NULL;
    int repro = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            seed = parse_u64(argv[++i], "seed");
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            iters = parse_long(argv[++i], "iteration count");
        } else if (strcmp(argv[i], "--time") == 0 && i + 1 < argc) {
            budget = parse_double(argv[++i], "time budget");
        } else if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
            input = argv[++i];
        } else if (strcmp(argv[i], "--corpus") == 0 && i + 1 < argc) {
            corpus = argv[++i];
        } else if (strcmp(argv[i], "--dump-iter") == 0 && i + 2 < argc) {
            g_dump_iter = parse_long(argv[++i], "dump iteration");
            g_dump_path = argv[++i];
        } else if (strcmp(argv[i], "--verbose") == 0) {
            g_verbose = 1;
        } else if (strcmp(argv[i], "--repro") == 0) {
            repro = 1;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "fuzz_dex: unknown or incomplete option: %s\n",
                    argv[i]);
            usage(stderr);
            return 2;
        }
    }
    if (repro && corpus) {
        fprintf(stderr, "fuzz_dex: --repro and --corpus are exclusive\n");
        return 2;
    }
    if (seed == 0) seed = 1;
    g_seed_value = seed;
    g_rng = seed;

    g_synth_len = build_synthetic(g_synth, sizeof(g_synth));
    if (g_synth_len == 0) fuzz_die("internal: cannot build synthetic seed");

    if (input) {
        int err = 0;
        g_seed = read_bytes(input, &g_seed_len, 1, &err);
        if (!g_seed) {
            fprintf(stderr, "fuzz_dex: cannot read %s: %s\n", input,
                    strerror(err));
            return 2;
        }
        printf("fuzz_dex: seed source=%s size=%zu\n", input, g_seed_len);
    } else {
        g_seed = malloc(g_synth_len);
        if (!g_seed) fuzz_die("out of memory");
        memcpy(g_seed, g_synth, g_synth_len);
        g_seed_len = g_synth_len;
        printf("fuzz_dex: seed source=synthetic size=%zu\n", g_seed_len);
    }
    g_seed2 = g_synth;
    g_seed2_len = g_synth_len;

    g_buf = malloc(MAX_DEX_BYTES);
    if (!g_buf) fuzz_die("out of memory");

    g_shared = mmap(NULL, sizeof(*g_shared), PROT_READ | PROT_WRITE,
                    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (g_shared == MAP_FAILED) {
        g_shared = NULL;
        fuzz_die("mmap failed");
    }
    memset(g_shared, 0, sizeof(*g_shared));

    g_err_file = tmpfile();
    if (!g_err_file) fuzz_die("tmpfile failed");
    g_err_fd = fileno(g_err_file);
    if (g_err_fd < 0) fuzz_die("fileno failed");

    if (repro) {
        int rc = repro_mode();
        cleanup();
        return rc;
    }

    if (corpus) {
        run_corpus(corpus, budget);
    } else {
        run_campaign(iters, budget);
    }

    leak_probe("synthetic", g_synth, g_synth_len);
    if (g_seed != g_synth && g_seed_len != g_synth_len)
        leak_probe("seed", g_seed, g_seed_len);
    else if (g_seed != g_synth && memcmp(g_seed, g_synth, g_seed_len) != 0)
        leak_probe("seed", g_seed, g_seed_len);

    if (g_nfindings > 0) {
        printf("fuzz_dex: findings=%d\n", g_nfindings);
        for (int i = 0; i < g_nfindings; i++) {
            finding *f = &g_findings[i];
            printf("  #%d x%d first_iter=%d size=%zu stage=%s:\n     %s\n",
                   i + 1, f->count, f->first_iter, f->first_size,
                   stage_name(f->stage), f->summary);
            if (f->best && f->best_len > 0 && f->best_len <= 512) {
                printf("     best_iter=%d repro hex: ", f->best_iter);
                print_hex(f->best, f->best_len);
            } else if (f->best) {
                printf("     best_iter=%d repro kept: %zu bytes (not printed)\n",
                       f->best_iter, f->best_len);
            }
        }
        printf("fuzz_dex: NOTE: dex_parse() is called on unvalidated input by "
               "this harness; see the reproducer above and --repro.\n");
    }

    int failed = g_crashes > 0;
    printf("RESULT: %s\n", failed ? "FAIL" : "PASS");
    cleanup();
    return failed ? 1 : 0;
}
