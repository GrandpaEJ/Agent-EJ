/* Shared mutable state definitions for the split fuzz_dex harness.
 * Every field is defined here and declared extern in fuzz_dex_internal.h. */

#include "fuzz_dex_internal.h"

uint64_t g_rng;
unsigned long long g_seed_value;

uint8_t *g_buf;            /* mutation workspace, MAX_DEX_BYTES */
uint8_t *g_seed;           /* loaded or synthetic seed (owned) */
size_t g_seed_len;
const uint8_t *g_seed2;    /* second source for splice (borrowed) */
size_t g_seed2_len;
uint8_t g_synth[0x100];    /* tiny valid DEX, always available */
size_t g_synth_len;

int g_verbose;
long g_dump_iter = -1;
const char *g_dump_path;
int g_err_fd = -1;
FILE *g_err_file;
shared_state *g_shared;

finding g_findings[MAX_FINDINGS];
int g_nfindings;
int g_crashes;
int g_hangs;
int g_retry_budget; /* bounded re-runs of the analysis layer after a parse crash */
