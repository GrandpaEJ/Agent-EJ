/* Directory corpus driver for fuzz_dex: each regular file is run once. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fuzz_dex_internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int name_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static char **list_corpus(const char *dir, int *out_n) {
    *out_n = -1;
    DIR *d = opendir(dir);
    if (!d) return NULL;
    char **names = NULL;
    int n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        size_t need = strlen(dir) + 1 + strlen(e->d_name) + 1;
        char *path = malloc(need);
        if (!path) break;
        snprintf(path, need, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
            free(path);
            continue;
        }
        if (n == cap) {
            int ncap = cap ? cap * 2 : 32;
            char **nn = realloc(names, (size_t)ncap * sizeof(*names));
            if (!nn) {
                free(path);
                break;
            }
            names = nn;
            cap = ncap;
        }
        names[n++] = path;
    }
    closedir(d);
    if (n > 1) qsort(names, (size_t)n, sizeof(*names), name_cmp);
    *out_n = n;
    return names;
}

void run_corpus(const char *dir, double budget) {
    double start = now_sec();
    double deadline = budget > 0.0 ? start + budget : 0.0;
    int count = 0;
    int skipped = 0;
    int time_hit = 0;
    unsigned long long parse_ok = 0, stats_ok = 0, refs_ok = 0, diff_ok = 0;
    g_retry_budget = 64;

    int n = 0;
    char **names = list_corpus(dir, &n);
    if (n < 0) {
        fprintf(stderr, "fuzz_dex: cannot read corpus directory %s: %s\n",
                dir, strerror(errno));
        exit(2);
    }
    int i = 0;
    for (; i < n; i++) {
        if (deadline > 0.0 && now_sec() >= deadline) {
            time_hit = 1;
            break;
        }
        size_t len = 0;
        int err = 0;
        uint8_t *p = read_bytes(names[i], &len, 0, &err);
        if (!p) {
            printf("corpus: skip %s (%s)\n", names[i], strerror(err));
            skipped++;
            free(names[i]);
            continue;
        }
        run_one(p, len, i, &parse_ok, &stats_ok, &refs_ok, &diff_ok);
        if (g_verbose) {
            printf("corpus: %s size=%zu parse=%llu stats=%llu refs=%llu diff=%llu\n",
                   names[i], len, parse_ok, stats_ok, refs_ok, diff_ok);
        }
        free(p);
        free(names[i]);
        count++;
    }
    for (int j = i; j < n; j++) {
        /* Entries not reached because of the time budget. */
        free(names[j]);
        skipped++;
    }
    free(names);

    double elapsed = now_sec() - start;
    if (time_hit)
        printf("fuzz_dex: time budget %.1fs reached after %d file(s)\n",
               budget, count);
    printf("fuzz_dex: corpus=%s files=%d skipped=%d elapsed=%.2fs "
           "parse_ok=%llu stats_ok=%llu refs_ok=%llu diff_ok=%llu "
           "crashes=%d hangs=%d\n",
           dir, count, skipped, elapsed, parse_ok, stats_ok, refs_ok, diff_ok,
           g_crashes, g_hangs);
}
