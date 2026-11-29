/*
 * Shared declarations for the split native DEX fuzz harness.
 *
 * The harness was one translation unit; it is now organised as:
 *   fuzz_dex.c          CLI, setup/teardown, main
 *   fuzz_dex_state.c    definitions for the shared mutable state
 *   fuzz_dex_mutate.c   deterministic PRNG, synthetic seed, file IO, mutations
 *   fuzz_dex_ops.c      target calls and forked-child execution
 *   fuzz_dex_campaign.c mutation campaign, failure recording, leak probe
 *   fuzz_dex_corpus.c   directory corpus driver
 *   fuzz_dex_known.c    embedded regression reproducers and --repro mode
 *
 * Behaviour (seeds, mutation distribution, iteration counts, flags, exit
 * codes and repro blobs) is unchanged by the split.
 */
#ifndef FUZZ_DEX_INTERNAL_H
#define FUZZ_DEX_INTERNAL_H

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define MAX_DEX_BYTES  (4u * 1024u * 1024u) /* hard buffer cap */
#define MAX_EXTEND     (1024u * 1024u)      /* largest single extension */
#define SMALL_RANGE    4096u                /* duplicate/delete/splice range */
#define CHILD_SECONDS  5                    /* a child that runs longer is a hang */
#define MAX_FINDINGS   12
#define MAX_TRACE      8192
#define MAX_SUMMARY    256
#define REPRO_KEPT     65536u

enum {
    STAGE_IDLE = 0,
    STAGE_PARSE,
    STAGE_ACCESSORS,
    STAGE_STATS,
    STAGE_REFS_OPEN,
    STAGE_REFS_QUERY,
    STAGE_DIFF,
    STAGE_DONE
};

typedef struct {
    volatile int stage;
    volatile int parse_ok, stats_ok, refs_ok, diff_ok;
} shared_state;

typedef struct {
    int failed, signaled, code, stage, hang;
    int parse_ok, stats_ok, refs_ok, diff_ok;
    char summary[MAX_SUMMARY];
    char trace[MAX_TRACE];
} run_result;

typedef struct {
    char summary[MAX_SUMMARY];
    int count, first_iter, stage;
    size_t first_size;
    uint8_t *best;
    size_t best_len;
    int best_iter;
} finding;

extern uint64_t g_rng;
extern unsigned long long g_seed_value;

extern uint8_t *g_buf;            /* mutation workspace, MAX_DEX_BYTES */
extern uint8_t *g_seed;           /* loaded or synthetic seed (owned) */
extern size_t g_seed_len;
extern const uint8_t *g_seed2;    /* second source for splice (borrowed) */
extern size_t g_seed2_len;
extern uint8_t g_synth[0x100];    /* tiny valid DEX, always available */
extern size_t g_synth_len;

extern int g_verbose;
extern long g_dump_iter;
extern const char *g_dump_path;
extern int g_err_fd;
extern FILE *g_err_file;
extern shared_state *g_shared;

extern finding g_findings[MAX_FINDINGS];
extern int g_nfindings;
extern int g_crashes;
extern int g_hangs;
extern int g_retry_budget;

void fuzz_die(const char *msg);
const char *stage_name(int stage);

/* fuzz_dex_mutate.c */
size_t build_synthetic(uint8_t *b, size_t cap);
uint8_t *read_bytes(const char *path, size_t *out_len, int truncate,
                    int *out_err);
void mutate(uint8_t *buf, size_t *lenp, size_t cap);

/* fuzz_dex_ops.c */
void run_isolated(const uint8_t *buf, size_t len, const uint8_t *seed,
                  size_t seed_len, int iter, int skip_parse,
                  int show_stderr, run_result *res);

/* fuzz_dex_campaign.c */
double now_sec(void);
void print_hex(const uint8_t *p, size_t n);
void run_one(const uint8_t *buf, size_t len, int iter,
             unsigned long long *parse_ok, unsigned long long *stats_ok,
             unsigned long long *refs_ok, unsigned long long *diff_ok);
void run_campaign(long iters, double budget);
void leak_probe(const char *what, const uint8_t *data, size_t size);

/* fuzz_dex_corpus.c */
void run_corpus(const char *dir, double budget);

/* fuzz_dex_known.c */
int repro_mode(void);

#endif
