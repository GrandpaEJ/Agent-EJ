/* Target calls and forked-child execution for fuzz_dex.
 * A finding is any non-zero exit, fatal signal, sanitizer abort or hang. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fuzz_dex_internal.h"

#include "formats.h"
#include "dex_analysis.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

const char *stage_name(int stage) {
    switch (stage) {
    case STAGE_IDLE: return "idle";
    case STAGE_PARSE: return "dex_parse";
    case STAGE_ACCESSORS: return "accessors";
    case STAGE_STATS: return "dex_stats";
    case STAGE_REFS_OPEN: return "dex_refs_open";
    case STAGE_REFS_QUERY: return "dex_refs_query";
    case STAGE_DIFF: return "dex_diff";
    case STAGE_DONE: return "done";
    default: return "unknown";
    }
}

/* ---- target calls (run in a child) -------------------------------------- */

static void target_run(const uint8_t *buf, size_t len, const uint8_t *seed,
                       size_t seed_len, shared_state *sh, int iter,
                       int skip_parse) {
    if (!skip_parse) {
        sh->stage = STAGE_PARSE;
        dex_ctx *c = dex_parse(buf, len);
        if (c) {
            sh->parse_ok = 1;
            sh->stage = STAGE_ACCESSORS;
            uint32_t classes = dex_class_count(c);
            uint32_t strings = dex_string_count(c);
            (void)classes;
            for (uint32_t k = 0; k < 3 && strings; k++) {
                uint32_t idx = (uint32_t)(((uint64_t)(uint32_t)iter *
                                           2654435761u + k * 97u) % strings);
                const char *s = dex_string_at(c, idx);
                if (s) (void)strlen(s);
            }
            dex_free(c);
        }
    }

    sh->stage = STAGE_STATS;
    if (len >= 0x70) {
        dex_stats_t st;
        if (dex_stats(buf, len, &st) == 0) {
            volatile uint32_t sink = st.classes + st.methods + st.refs_string;
            (void)sink;
            sh->stats_ok = 1;
        }
    }

    sh->stage = STAGE_REFS_OPEN;
    dex_refs *r = dex_refs_open(buf, len);
    if (r) {
        sh->refs_ok = 1;
        sh->stage = STAGE_REFS_QUERY;
        if (len <= 256u * 1024u || (iter & 15) == 0) {
            uint32_t count = 0;
            (void)dex_refs_method_callers(r, "a", &count);
            char *j = dex_refs_find_methods(r, "a", 5);
            free(j);
            char *callees = dex_refs_callees_json(r, "Lcom/example/Foo;", 8);
            free(callees);
        }
        dex_refs_close(r);
    }

    sh->stage = STAGE_DIFF;
    if ((iter & 31) == 0) {
        char *d = dex_diff_json(buf, len, seed, seed_len);
        if (d) sh->diff_ok = 1;
        free(d);
    }
    sh->stage = STAGE_DONE;
}

/* ---- isolated execution ------------------------------------------------- */

static void copy_line(const char *s, char *out, size_t cap) {
    size_t i = 0;
    if (cap == 0) return;
    while (s[i] && s[i] != '\n' && s[i] != '\r' && i + 1 < cap) {
        out[i] = s[i];
        i++;
    }
    out[i] = '\0';
}

static void extract_summary(const char *trace, int signaled, int code,
                            int stage, char *out, size_t cap) {
    const char *best = NULL;
    for (const char *p = trace; (p = strstr(p, "SUMMARY: ")) != NULL; p += 9)
        best = p;
    if (best) {
        copy_line(best, out, cap);
        return;
    }
    const char *last = NULL;
    for (const char *p = trace; (p = strstr(p, "runtime error:")) != NULL; p += 14)
        last = p;
    if (last) {
        const char *start = last;
        while (start > trace && start[-1] != '\n') start--;
        copy_line(start, out, cap);
        return;
    }
    if ((best = strstr(trace, "ERROR: AddressSanitizer")) != NULL ||
        (best = strstr(trace, "ERROR: LeakSanitizer")) != NULL) {
        copy_line(best, out, cap);
        return;
    }
    if (signaled == SIGALRM)
        snprintf(out, cap, "hang: SIGALRM at stage %s", stage_name(stage));
    else if (signaled)
        snprintf(out, cap, "signal %d at stage %s", signaled, stage_name(stage));
    else
        snprintf(out, cap, "exit code %d at stage %s", code, stage_name(stage));
}

void run_isolated(const uint8_t *buf, size_t len, const uint8_t *seed,
                  size_t seed_len, int iter, int skip_parse,
                  int show_stderr, run_result *res) {
    memset(res, 0, sizeof(*res));
    if (!g_shared || g_err_fd < 0) {
        snprintf(res->summary, sizeof(res->summary), "harness: missing shared state");
        res->failed = 1;
        return;
    }
    g_shared->stage = STAGE_IDLE;
    g_shared->parse_ok = 0;
    g_shared->stats_ok = 0;
    g_shared->refs_ok = 0;
    g_shared->diff_ok = 0;

    fflush(NULL);
    if (!show_stderr) {
        if (ftruncate(g_err_fd, 0) != 0 || lseek(g_err_fd, 0, SEEK_SET) < 0) {
            snprintf(res->summary, sizeof(res->summary), "harness: temp file error");
            res->failed = 1;
            return;
        }
    }

    pid_t pid = fork();
    if (pid < 0) {
        perror("fuzz_dex: fork");
        exit(2);
    }
    if (pid == 0) {
        alarm(CHILD_SECONDS);
        if (!show_stderr && dup2(g_err_fd, STDERR_FILENO) < 0)
            _exit(120);
        target_run(buf, len, seed, seed_len, g_shared, iter, skip_parse);
        _exit(0);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror("fuzz_dex: waitpid");
        exit(2);
    }

    res->stage = g_shared->stage;
    res->parse_ok = g_shared->parse_ok;
    res->stats_ok = g_shared->stats_ok;
    res->refs_ok = g_shared->refs_ok;
    res->diff_ok = g_shared->diff_ok;

    if (WIFEXITED(status)) {
        res->code = WEXITSTATUS(status);
        if (res->code != 0) res->failed = 1;
    } else if (WIFSIGNALED(status)) {
        res->signaled = WTERMSIG(status);
        res->failed = 1;
        if (res->signaled == SIGALRM) res->hang = 1;
    } else {
        res->failed = 1;
    }

    if (!show_stderr && res->failed) {
        ssize_t n = pread(g_err_fd, res->trace, sizeof(res->trace) - 1, 0);
        if (n > 0) res->trace[n] = '\0';
    }
    extract_summary(res->trace, res->signaled, res->code, res->stage,
                    res->summary, sizeof(res->summary));
}
