/*
 * sysinfo.c — allocation-free /proc CPU/RAM sampling for Linux and Android.
 * Missing files only zero fields; stack scratch, no heap and no globals.
 */

#include "sysinfo.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define EJ_PROC_BUF 8192u

static const char *next_line(const char *p) {
    const char *nl = strchr(p, '\n');
    return nl ? nl + 1 : NULL;
}

/* One open and one read (retried on EINTR); no stdio buffer, no heap. */
static int read_proc(const char *path, char *buf, size_t cap) {
    if (!path || !buf || cap < 2) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n;
    do {
        n = read(fd, buf, cap - 1);
    } while (n < 0 && errno == EINTR);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    return (int)n;
}

static unsigned long long sat_add(unsigned long long a, unsigned long long b) {
    return a > ULLONG_MAX - b ? ULLONG_MAX : a + b;
}

static unsigned long long sat_sub(unsigned long long a, unsigned long long b) {
    return a >= b ? a - b : 0;
}

/* jiffies -> milliseconds, saturating instead of overflowing. */
static unsigned long long jiffies_ms(unsigned long long j, unsigned long long hz) {
    if (j > ULLONG_MAX / 1000ull) return ULLONG_MAX;
    return j * 1000ull / hz;
}

static unsigned long long read_hz(void) {
    long hz = sysconf(_SC_CLK_TCK);
    return hz > 0 ? (unsigned long long)hz : 100ull;
}

/* Parse "cpu " or "cpuN" plus up to eight counters. Returns 0 on success. */
static int parse_cpu_line(const char *line, const char *tag, int aggregate,
                          ej_cpu_times *out) {
    size_t tl = strlen(tag);
    if (!line || !out || strncmp(line, tag, tl) != 0) return -1;
    if (line[tl] != ' ' && line[tl] != '\t') return -1;

    const char *p = line + tl;
    unsigned long long j[8] = {0};
    int n = 0;
    while (n < 8) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '\n' || *p == '+' || *p == '-') break;
        char *end = NULL;
        unsigned long long v = strtoull(p, &end, 10);
        if (end == p) break;
        j[n++] = v;
        p = end;
    }
    if (n < 4) return -1; /* user, nice, system and idle are mandatory */

    unsigned long long hz = read_hz();
    memset(out, 0, sizeof(*out));
    out->user_ms = jiffies_ms(j[0], hz); out->nice_ms = jiffies_ms(j[1], hz);
    out->sys_ms = jiffies_ms(j[2], hz); out->idle_ms = jiffies_ms(j[3], hz);
    out->iowait_ms = jiffies_ms(j[4], hz); out->irq_ms = jiffies_ms(j[5], hz);
    out->softirq_ms = jiffies_ms(j[6], hz); out->steal_ms = jiffies_ms(j[7], hz);
    out->total_ms = sat_add(sat_add(sat_add(out->user_ms, out->nice_ms),
        sat_add(out->sys_ms, out->idle_ms)), sat_add(sat_add(out->iowait_ms,
        out->irq_ms), sat_add(out->softirq_ms, out->steal_ms)));
    out->busy_ms = sat_sub(sat_sub(out->total_ms, out->idle_ms), out->iowait_ms);
    out->ncpu = aggregate ? sysinfo_cpu_count() : 1;
    return 0;
}

static int read_kb(const char *buf, const char *key, unsigned long long *out) {
    size_t kl = strlen(key);
    for (const char *p = buf; p && *p; p = next_line(p)) {
        if (strncmp(p, key, kl) != 0 || p[kl] != ':') continue;
        const char *q = p + kl + 1;
        while (*q == ' ' || *q == '\t') q++;
        if (*q < '0' || *q > '9') return -1;
        char *end = NULL;
        unsigned long long v = strtoull(q, &end, 10);
        if (end == q) return -1;
        *out = v;
        return 0;
    }
    return -1;
}

static int parse_meminfo(const char *buf, ej_sysinfo *si) {
    int n = 0;
    n += read_kb(buf, "MemTotal", &si->total_kb) == 0;
    n += read_kb(buf, "MemFree", &si->free_kb) == 0;
    n += read_kb(buf, "MemAvailable", &si->available_kb) == 0;
    n += read_kb(buf, "Buffers", &si->buffers_kb) == 0;
    n += read_kb(buf, "Cached", &si->cached_kb) == 0;
    n += read_kb(buf, "SwapTotal", &si->swap_total_kb) == 0;
    n += read_kb(buf, "SwapFree", &si->swap_free_kb) == 0;
    return n;
}

static double finite_or_zero(double v) {
    return isfinite(v) ? v : 0.0;
}

static void parse_loadavg(const char *buf, ej_sysinfo *si) {
    double a = 0.0, b = 0.0, c = 0.0;
    int n = sscanf(buf, "%lf %lf %lf", &a, &b, &c);
    if (n >= 1) si->load1 = finite_or_zero(a);
    if (n >= 2) si->load5 = finite_or_zero(b);
    if (n >= 3) si->load15 = finite_or_zero(c);
}

static unsigned long long parse_uptime(const char *buf) {
    double v = 0.0;
    if (sscanf(buf, "%lf", &v) != 1 || !isfinite(v) || v <= 0.0) return 0;
    if (v >= (double)ULLONG_MAX) return ULLONG_MAX;
    return (unsigned long long)v;
}

int sysinfo_cpu_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n < 1 ? 1 : (n > INT_MAX ? INT_MAX : (int)n);
}

int sysinfo_read(ej_sysinfo *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->cpu_count = sysinfo_cpu_count();
    if (out->cpu_count > EJ_SYSINFO_MAX_CPU) out->cpu_count = EJ_SYSINFO_MAX_CPU;

    char buf[EJ_PROC_BUF];
    int got_mem = 0, got_stat = 0;
    if (read_proc("/proc/meminfo", buf, sizeof(buf)) > 0) got_mem = parse_meminfo(buf, out) > 0;
    if (read_proc("/proc/stat", buf, sizeof(buf)) > 0) {
        ej_cpu_times tmp;
        const char *p = buf;
        while (p && *p && parse_cpu_line(p, "cpu", 1, &tmp) != 0) p = next_line(p);
        got_stat = p && *p;
    }
    if (read_proc("/proc/loadavg", buf, sizeof(buf)) > 0) parse_loadavg(buf, out);
    if (read_proc("/proc/uptime", buf, sizeof(buf)) > 0) out->uptime_s = parse_uptime(buf);
    return (got_mem || got_stat) ? 0 : -1;
}

int sysinfo_cpu_read(ej_cpu_times *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    char buf[EJ_PROC_BUF];
    if (read_proc("/proc/stat", buf, sizeof(buf)) <= 0) return -1;
    for (const char *p = buf; p && *p; p = next_line(p)) if (parse_cpu_line(p, "cpu", 1, out) == 0) return 0;
    return -1;
}

int sysinfo_cpu_read_core(int core, ej_cpu_times *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    int maxcore = sysinfo_cpu_count();
    if (maxcore > EJ_SYSINFO_MAX_CPU) maxcore = EJ_SYSINFO_MAX_CPU;
    if (core < 0 || core >= maxcore) return -1;
    char tag[16];
    int tl = snprintf(tag, sizeof(tag), "cpu%d", core);
    if (tl <= 0 || (size_t)tl >= sizeof(tag)) return -1;
    char buf[EJ_PROC_BUF];
    if (read_proc("/proc/stat", buf, sizeof(buf)) <= 0) return -1;
    for (const char *p = buf; p && *p; p = next_line(p)) if (parse_cpu_line(p, tag, 0, out) == 0) return 0;
    return -1;
}

/* Floor(busy * 100 / total) in 0..100, avoiding 64-bit multiplication overflow. */
static int percent_of(unsigned long long busy, unsigned long long total) {
    if (total == 0) return -1;
    if (busy >= total) return 100;
    int pct = (int)((double)busy * 100.0 / (double)total);
    return pct < 0 ? 0 : (pct > 100 ? 100 : pct);
}

int sysinfo_cpu_percent(const ej_cpu_times *before, const ej_cpu_times *after,
                        int *out_pct) {
    if (!out_pct) return -1;
    *out_pct = 0;
    if (!before || !after) return -1;
    unsigned long long total = sat_sub(after->total_ms, before->total_ms);
    unsigned long long busy = sat_sub(after->busy_ms, before->busy_ms);
    int pct = percent_of(busy, total);
    if (pct < 0) return -1;
    *out_pct = pct;
    return 0;
}

int sysinfo_cpu_cores_percent(const ej_cpu_times *before,
                              const ej_cpu_times *after, int *out_pct,
                              int max) {
    if (!before || !after || !out_pct) return -1;
    if (max <= 0) return 0;
    if (max > EJ_SYSINFO_MAX_CPU) max = EJ_SYSINFO_MAX_CPU;
    for (int i = 0; i < max; i++) {
        int pct;
        if (sysinfo_cpu_percent(&before[i], &after[i], &pct) != 0) pct = -1;
        out_pct[i] = pct;
    }
    return max;
}

int sysinfo_format_json(const ej_sysinfo *si, const ej_cpu_times *cpu,
                        char *buf, size_t cap) {
    ej_sysinfo zero_si = {0};
    ej_cpu_times zero_cpu = {0};
    if (!si) si = &zero_si;
    if (!cpu) cpu = &zero_cpu;
    if (!buf) cap = 0;

    int pct = percent_of(cpu->busy_ms, cpu->total_ms);
    if (pct < 0) pct = 0;
    int n = snprintf(buf, cap,
        "{\"mem_total_kb\":%llu,\"mem_free_kb\":%llu,"
        "\"mem_available_kb\":%llu,\"buffers_kb\":%llu,\"cached_kb\":%llu,"
        "\"swap_total_kb\":%llu,\"swap_free_kb\":%llu,"
        "\"load1\":%.2f,\"load5\":%.2f,\"load15\":%.2f,"
        "\"cpu\":{\"user_ms\":%llu,\"sys_ms\":%llu,\"idle_ms\":%llu,"
        "\"total_ms\":%llu,\"busy_ms\":%llu,\"pct\":%d},"
        "\"uptime_s\":%llu,\"ncpu\":%d}",
        si->total_kb, si->free_kb, si->available_kb, si->buffers_kb,
        si->cached_kb, si->swap_total_kb, si->swap_free_kb,
        finite_or_zero(si->load1), finite_or_zero(si->load5),
        finite_or_zero(si->load15), cpu->user_ms, cpu->sys_ms, cpu->idle_ms,
        cpu->total_ms, cpu->busy_ms, pct, si->uptime_s, si->cpu_count);
    return n < 0 ? -1 : n;
}
