#ifndef EJ_SYSINFO_H
#define EJ_SYSINFO_H

/*
 * System-wide CPU/RAM sampling (complements the process-only metrics module).
 *
 * Linux and Android/bionic: reads /proc/meminfo, /proc/stat, /proc/loadavg
 * and /proc/uptime. No Android-specific APIs are used. Every missing or
 * unreadable file merely leaves its fields at 0; sysinfo_read() still succeeds
 * when at least meminfo or stat was usable.
 *
 * Thread-safety / allocation:
 *  - No global mutable state and no heap allocation: scratch data lives on the
 *    stack (8 KiB per sampled file). Calls are safe from any thread as long as
 *    distinct output objects are used.
 *  - sysinfo_format_json() follows snprintf() semantics: it returns the number
 *    of bytes needed (excluding the NUL) even when truncated. A NULL buffer or
 *    zero capacity is accepted for sizing.
 *  - All counters are unsigned and deltas saturate instead of wrapping.
 */

#include <stddef.h>

#define EJ_SYSINFO_MAX_CPU 32

typedef struct {
    unsigned long long total_kb, free_kb, available_kb, buffers_kb, cached_kb;
    unsigned long long swap_total_kb, swap_free_kb;
    unsigned long long uptime_s;
    double load1, load5, load15;
    int cpu_count;                 /* online CPUs, capped at EJ_SYSINFO_MAX_CPU */
} ej_sysinfo;

typedef struct {
    /* CPUs represented by this sample: the aggregate "cpu " line reports the
     * online CPU count (sysinfo_cpu_count()), a single "cpuN" line reports 1.
     * Per-core percentages are delivered through sysinfo_cpu_cores_percent(),
     * so no per-core arrays live here. */
    int ncpu;
    unsigned long long user_ms, nice_ms, sys_ms, idle_ms, iowait_ms, irq_ms,
                       softirq_ms, steal_ms;
    unsigned long long total_ms;   /* sum of the eight fields above */
    unsigned long long busy_ms;    /* total_ms - idle_ms - iowait_ms (saturating) */
} ej_cpu_times;

/* Sample host memory, load and uptime. Zero-fills *out first.
 * Returns 0 if at least meminfo or stat was readable, -1 otherwise (or NULL). */
int  sysinfo_read(ej_sysinfo *out);

/* Read the aggregate "cpu " line of /proc/stat. Returns 0 on success, -1 if the
 * file or line is unavailable (out is zero-filled on failure). */
int  sysinfo_cpu_read(ej_cpu_times *out);

/* Read one "cpuN" line (0 <= core < min(sysinfo_cpu_count(),
 * EJ_SYSINFO_MAX_CPU)). Returns 0 on success, -1 for NULL output, a
 * negative/offline core or a missing line (out is zero-filled on failure). */
int  sysinfo_cpu_read_core(int core, ej_cpu_times *out);

/* Online CPU count via sysconf(_SC_NPROCESSORS_ONLN), always >= 1. */
int  sysinfo_cpu_count(void);

/* Utilization percentage between two samples: busy delta / total delta,
 * rounded down and clamped to 0..100. Returns -1 for NULL arguments or a zero
 * total delta (in which case *out_pct is set to 0). */
int  sysinfo_cpu_percent(const ej_cpu_times *before, const ej_cpu_times *after,
                         int *out_pct);

/* One-line JSON with memory, swap, load, aggregate CPU, uptime and ncpu.
 * CPU percentages are derived from the supplied sample (busy/total). NULL
 * inputs are treated as zeroed snapshots and non-finite loads are printed as
 * 0.00. Returns needed/written bytes (snprintf semantics), or -1 on failure. */
int  sysinfo_format_json(const ej_sysinfo *si, const ej_cpu_times *cpu,
                         char *buf, size_t cap);

/* Per-core utilization over a delta; before/after are arrays of core samples
 * (e.g. filled by sysinfo_cpu_read_core(0..n-1)). Writes at most max entries
 * and never more than EJ_SYSINFO_MAX_CPU. Returns the number of entries
 * written (0 when max <= 0), or -1 for NULL arguments. Entries whose delta is
 * invalid (e.g. a missing core) are set to -1. */
int  sysinfo_cpu_cores_percent(const ej_cpu_times *before,
                               const ej_cpu_times *after, int *out_pct,
                               int max);

#endif /* EJ_SYSINFO_H */
