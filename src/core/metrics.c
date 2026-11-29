/*
 * metrics.c — allocation-free process CPU/RAM/wall-clock sampling.
 *
 * /proc is optional (containers, bionic restrictions): when it is absent the
 * affected fields remain 0 and sampling still succeeds as long as getrusage
 * or the monotonic clock works. No global mutable state, no heap allocation.
 */

#include "metrics.h"

#include <fcntl.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>

#define EJ_JSON_FMT \
    "{\"pid\":%d,\"threads\":%d,\"rss_kb\":%llu,\"peak_rss_kb\":%llu," \
    "\"vm_kb\":%llu,\"cpu_user_ms\":%llu,\"cpu_sys_ms\":%llu," \
    "\"wall_ms\":%llu}"

/* Read at most cap-1 bytes of a small file into buf, NUL-terminating it.
 * open/read/close avoids the stdio buffer allocation. */
static int read_small(const char *path, char *buf, size_t cap) {
    if (!buf || cap < 2) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    return 0;
}

/* Parse the idx-th (0-based) whitespace-separated unsigned decimal field. */
static int parse_field_u64(const char *s, int idx, unsigned long long *out) {
    int field = 0;
    const char *p = s;
    while (p && *p) {
        while (*p == ' ' || *p == '\t' || *p == '\n') p++;
        if (!*p) break;
        if (field == idx) {
            unsigned long long v = 0;
            if (*p < '0' || *p > '9') return -1;
            while (*p >= '0' && *p <= '9') {
                unsigned d = (unsigned)(*p - '0');
                if (v > (ULLONG_MAX - d) / 10u) return -1;
                v = v * 10u + d;
                p++;
            }
            *out = v;
            return 0;
        }
        while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
        field++;
    }
    return -1;
}

/* "Threads:" lives in the first few hundred bytes of /proc/self/status. */
static int parse_status_threads(const char *s) {
    const char *p = s;
    while (p && *p) {
        if (strncmp(p, "Threads:", 8) == 0) {
            const char *q = p + 8;
            unsigned long long v = 0;
            while (*q == ' ' || *q == '\t') q++;
            while (*q >= '0' && *q <= '9') {
                v = v * 10u + (unsigned)(*q - '0');
                q++;
            }
            return (int)(v > (unsigned long long)INT32_MAX ? INT32_MAX : v);
        }
        p = strchr(p, '\n');
        if (!p) break;
        p++;
    }
    return 0;
}

/* Linux/Android report ru_maxrss in KiB; Apple reports bytes. */
static unsigned long long normalize_maxrss(long v) {
    if (v <= 0) return 0;
#if defined(__APPLE__) || defined(__FreeBSD__)
    return (unsigned long long)v / 1024u;
#else
    return (unsigned long long)v;
#endif
}

static unsigned long long sat_sub_u64(unsigned long long a, unsigned long long b) {
    return a >= b ? a - b : 0;
}

static unsigned long long sat_add_u64(unsigned long long a, unsigned long long b) {
    return a > ULLONG_MAX - b ? ULLONG_MAX : a + b;
}

unsigned long long ej_metrics_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (unsigned long long)ts.tv_sec * 1000ull
         + (unsigned long long)ts.tv_nsec / 1000000ull;
}

int ej_metrics_read(ej_metrics *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));

    int usable = 0;
    out->pid = (int)getpid();

    struct rusage ru;
    memset(&ru, 0, sizeof(ru));
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
        usable = 1;
        out->cpu_user_ms = (unsigned long long)ru.ru_utime.tv_sec * 1000ull
                         + (unsigned long long)ru.ru_utime.tv_usec / 1000ull;
        out->cpu_sys_ms = (unsigned long long)ru.ru_stime.tv_sec * 1000ull
                        + (unsigned long long)ru.ru_stime.tv_usec / 1000ull;
        out->peak_rss_kb = normalize_maxrss(ru.ru_maxrss);
    }

    out->wall_ms = ej_metrics_now_ms();
    if (out->wall_ms != 0) usable = 1;

    char buf[1024];
    if (read_small("/proc/self/statm", buf, sizeof(buf)) == 0) {
        unsigned long long pages_vm = 0, pages_rss = 0;
        long page = sysconf(_SC_PAGESIZE);
        if (page <= 0) page = 4096;
        if (parse_field_u64(buf, 0, &pages_vm) == 0)
            out->vm_kb = pages_vm * (unsigned long long)page / 1024ull;
        if (parse_field_u64(buf, 1, &pages_rss) == 0)
            out->rss_kb = pages_rss * (unsigned long long)page / 1024ull;
    }

    char status[2048];
    if (read_small("/proc/self/status", status, sizeof(status)) == 0)
        out->threads = parse_status_threads(status);

    /* ru_maxrss is a high-water mark, but it was sampled above: pages
     * faulted in by the /proc reads may already exceed it. */
    if (out->peak_rss_kb < out->rss_kb) out->peak_rss_kb = out->rss_kb;

    return usable ? 0 : -1;
}

int ej_metrics_diff(const ej_metrics *before, const ej_metrics *after,
                    ej_metrics_delta *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!after) return -1;

    ej_metrics zero;
    if (!before) {
        memset(&zero, 0, sizeof(zero));
        before = &zero;
    }

    out->wall_ms = sat_sub_u64(after->wall_ms, before->wall_ms);
    out->cpu_ms = sat_add_u64(
        sat_sub_u64(after->cpu_user_ms, before->cpu_user_ms),
        sat_sub_u64(after->cpu_sys_ms, before->cpu_sys_ms));
    if (after->rss_kb >= before->rss_kb)
        out->rss_delta_kb = (long long)(after->rss_kb - before->rss_kb);
    else
        out->rss_delta_kb = -(long long)(before->rss_kb - after->rss_kb);
    out->peak_rss_kb = after->peak_rss_kb;
    out->rss_kb = after->rss_kb;
    return 0;
}

int ej_metrics_format_json(const ej_metrics *m, char *buf, size_t cap) {
    ej_metrics zero;
    if (!m) {
        memset(&zero, 0, sizeof(zero));
        m = &zero;
    }
    if (!buf) cap = 0;

    int n = snprintf(buf, cap, EJ_JSON_FMT,
                     m->pid, m->threads,
                     m->rss_kb, m->peak_rss_kb, m->vm_kb,
                     m->cpu_user_ms, m->cpu_sys_ms, m->wall_ms);
    return n < 0 ? -1 : n;
}

void ej_metrics_scope_begin(ej_metrics_scope *s) {
    if (!s) return;
    (void)ej_metrics_read(&s->start);
}

void ej_metrics_scope_end(const ej_metrics_scope *s, ej_metrics_delta *out) {
    if (!out) return;
    if (!s) {
        memset(out, 0, sizeof(*out));
        return;
    }
    ej_metrics end;
    (void)ej_metrics_read(&end);
    (void)ej_metrics_diff(&s->start, &end, out);
}
