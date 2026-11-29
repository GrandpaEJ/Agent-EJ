/* Mutation campaign, finding recorder and final leak probe for fuzz_dex. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fuzz_dex_internal.h"

#include "formats.h"
#include "dex_analysis.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- time --------------------------------------------------------------- */

double now_sec(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void print_hex(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) printf("%02x", p[i]);
    printf("\n");
}

static void record_failure(const run_result *r, int iter, const uint8_t *buf,
                           size_t len) {
    static int printed, uaf_printed;
    g_crashes++;
    if (r->hang) g_hangs++;

    int slot = -1;
    for (int i = 0; i < g_nfindings; i++) {
        if (strcmp(g_findings[i].summary, r->summary) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0 && g_nfindings < MAX_FINDINGS) {
        slot = g_nfindings++;
        memset(&g_findings[slot], 0, sizeof(g_findings[slot]));
        snprintf(g_findings[slot].summary, sizeof(g_findings[slot].summary),
                 "%s", r->summary);
        g_findings[slot].first_iter = iter;
        g_findings[slot].first_size = len;
        g_findings[slot].stage = r->stage;
    }
    if (slot >= 0) {
        g_findings[slot].count++;
        if (len <= REPRO_KEPT && (!g_findings[slot].best ||
                                  len < g_findings[slot].best_len)) {
            uint8_t *copy = malloc(len ? len : 1);
            if (copy) {
                if (len) memcpy(copy, buf, len);
                free(g_findings[slot].best);
                g_findings[slot].best = copy;
                g_findings[slot].best_len = len;
                g_findings[slot].best_iter = iter;
            }
        }
    }

    int show_trace = 0;
    if (printed < 10) {
        printed++;
        printf("CRASH seed=%llu iter=%d size=%zu stage=%s: %s\n",
               g_seed_value, iter, len, stage_name(r->stage), r->summary);
        show_trace = printed == 1;
    }
    if (!uaf_printed && strstr(r->summary, "use-after-free")) {
        show_trace = 1;
        uaf_printed = 1;
    }
    if (show_trace && r->trace[0]) {
        fputs("--- sanitizer trace ---\n", stdout);
        fputs(r->trace, stdout);
        fputs("--- end trace ---\n", stdout);
    }
}

/* ---- campaign ----------------------------------------------------------- */

void run_one(const uint8_t *buf, size_t len, int iter,
             unsigned long long *parse_ok, unsigned long long *stats_ok,
             unsigned long long *refs_ok, unsigned long long *diff_ok) {
    run_result r;
    run_isolated(buf, len, g_seed, g_seed_len, iter, 0, 0, &r);
    int counted_parse = r.parse_ok;
    int counted_stats = r.stats_ok;
    int counted_refs = r.refs_ok;
    int counted_diff = r.diff_ok;

    if (r.failed) {
        record_failure(&r, iter, buf, len);
        if ((r.stage == STAGE_PARSE || r.stage == STAGE_ACCESSORS) &&
            g_retry_budget > 0) {
            /* The raw parser died before the analysis layer ran: try the
             * validating entry points on the same bytes in a fresh child.
             * Bounded so parser crashes cannot starve the mutation budget. */
            g_retry_budget--;
            run_result r2;
            run_isolated(buf, len, g_seed, g_seed_len, iter, 1, 0, &r2);
            if (r2.failed) {
                record_failure(&r2, iter, buf, len);
            } else {
                counted_stats = r2.stats_ok;
                counted_refs = r2.refs_ok;
                counted_diff = r2.diff_ok;
            }
        }
    }

    *parse_ok += (unsigned long long)(counted_parse != 0);
    *stats_ok += (unsigned long long)(counted_stats != 0);
    *refs_ok += (unsigned long long)(counted_refs != 0);
    *diff_ok += (unsigned long long)(counted_diff != 0);
}

void run_campaign(long iters, double budget) {
    double start = now_sec();
    double deadline = budget > 0.0 ? start + budget : 0.0;
    g_retry_budget = 64;
    unsigned long long parse_ok = 0, stats_ok = 0, refs_ok = 0, diff_ok = 0;
    long done = 0;
    int time_hit = 0;

    for (long i = 0; i < iters; i++) {
        if (deadline > 0.0 && now_sec() >= deadline) {
            time_hit = 1;
            break;
        }
        size_t n = g_seed_len;
        if (n) memcpy(g_buf, g_seed, n);
        mutate(g_buf, &n, MAX_DEX_BYTES);

        if (i == g_dump_iter) {
            FILE *df = fopen(g_dump_path, "wb");
            if (!df) fuzz_die("cannot open --dump-iter output");
            int wr = n ? (fwrite(g_buf, 1, n, df) != n) : 0;
            int cl = fclose(df) != 0;
            if (wr || cl) fuzz_die("cannot write --dump-iter output");
            printf("fuzz_dex: dumped iteration %ld (%zu bytes) to %s\n",
                   i, n, g_dump_path);
        }

        /* Hand the child an exact-size allocation: a fixed 4 MiB workspace
         * would hide reads that run just past the logical end of the image
         * from ASan's heap redzones. */
        uint8_t *exact = malloc(n ? n : 1);
        if (!exact) fuzz_die("out of memory");
        if (n) memcpy(exact, g_buf, n);
        run_one(exact, n, (int)i, &parse_ok, &stats_ok, &refs_ok, &diff_ok);
        free(exact);
        done++;

        if (g_verbose) {
            printf("it=%ld size=%zu parse=%llu stats=%llu refs=%llu diff=%llu\n",
                   i, n, parse_ok, stats_ok, refs_ok, diff_ok);
        }
        if ((i + 1) % 500 == 0) {
            printf("progress: %ld/%ld iterations, %.2fs, %d crash(es)\n",
                   i + 1, iters, now_sec() - start, g_crashes);
        }
    }

    double elapsed = now_sec() - start;
    if (time_hit) {
        printf("fuzz_dex: time budget %.1fs reached after %ld iteration(s)\n",
               budget, done);
    }
    printf("fuzz_dex: completed=%ld requested=%ld elapsed=%.2fs seed=%llu "
           "parse_ok=%llu stats_ok=%llu refs_ok=%llu diff_ok=%llu "
           "crashes=%d hangs=%d\n",
           done, iters, elapsed, g_seed_value, parse_ok, stats_ok, refs_ok,
           diff_ok, g_crashes, g_hangs);
}

/* ---- final leak probe --------------------------------------------------- */

/* Runs the analysis API in-process on a validated image so LeakSanitizer
 * (when the toolchain provides it) sees any allocation the API forgets.
 * dex_stats() is the same validation the real analysis layer performs. */
void leak_probe(const char *what, const uint8_t *data, size_t size) {
    if (!data || size < 0x70) return;
    dex_stats_t st;
    if (dex_stats(data, size, &st) != 0) return;

    dex_ctx *c = dex_parse(data, size);
    if (c) {
        uint32_t sc = dex_string_count(c);
        for (uint32_t i = 0; i < 3 && i < sc; i++) (void)dex_string_at(c, i);
        (void)dex_class_count(c);
        dex_free(c);
    }
    char *j = dex_stats_json(data, size);
    free(j);
    dex_refs *r = dex_refs_open(data, size);
    if (r) {
        uint32_t n = 0;
        (void)dex_refs_method_callers(r, "a", &n);
        char *x = dex_refs_find_methods(r, "a", 5);
        free(x);
        const char *cls = st.largest_class[0] ? st.largest_class
                                              : "Lcom/example/Foo;";
        char *callees = dex_refs_callees_json(r, cls, 8);
        free(callees);
        dex_refs_close(r);
    }
    char *d = dex_diff_json(data, size, data, size);
    free(d);
    if (g_verbose)
        printf("leak probe: %s ok (%u classes, %u methods)\n",
               what, st.classes, st.methods);
}
