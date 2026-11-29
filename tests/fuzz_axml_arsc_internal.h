/*
 * Shared declarations for the split native AXML / resources.arsc fuzz harness.
 *
 *   fuzz_axml_arsc.c          CLI, helpers, validation dispatch, main
 *   fuzz_axml_arsc_mutate.c   PRNG, blobs, file input, mutations
 *   fuzz_axml_arsc_axml.c     AXML seed, target, truncation sweep, validation
 *   fuzz_axml_arsc_arsc.c     ARSC target and validation
 *   fuzz_axml_arsc_build.c    synthetic ARSC seed builders
 *   fuzz_axml_arsc_repro.c    embedded reproducers and --repro dispatch
 *
 * Behaviour (seeds, mutation distribution, iteration counts, flags and exit
 * codes) is unchanged by the split.
 */
#ifndef FUZZ_AXML_ARSC_INTERNAL_H
#define FUZZ_AXML_ARSC_INTERNAL_H

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define MAX_INPUT ((size_t)8u * 1024u * 1024u)
#define PROGRESS_EVERY 500u

typedef struct {
    uint8_t *p;
    size_t n;
} blob;

typedef struct {
    int kind_axml;
    int kind_arsc;
    uint64_t seed;
    unsigned long long iters;
    double time_limit;
    const char *input;
    int verbose;
    int sweep_truncate;
    int validate;
    const char *repro;
} options;

typedef struct {
    uint64_t state;
} rng_t;

void die(const char *fmt, ...);
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
double now_sec(void);

/* fuzz_axml_arsc_mutate.c */
uint64_t rng_u64(rng_t *r);
uint32_t rng_below(rng_t *r, uint32_t n);
blob blob_from(const uint8_t *p, size_t n);
void blob_free(blob *b);
int blob_resize(blob *b, size_t n);
int read_blob(const char *path, blob *out);
int mutate(blob *b, rng_t *r);

/* fuzz_axml.c */
blob build_axml_seed(void);
int run_axml(const blob *seed, const options *o, double deadline);
int sweep_axml(const blob *seed);
int validate_axml(const options *o);

/* fuzz_arsc.c */
int run_arsc(blob *seeds, int seed_count, const options *o, double deadline);
int validate_arsc(const options *o);

/* fuzz_arsc_build.c */
blob build_arsc_synthetic(void);
blob build_arsc_minimal(void);

/* fuzz_axml_arsc_repro.c */
void run_repro(const char *which);

#endif
