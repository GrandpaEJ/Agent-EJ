#ifndef METRICS_H
#define METRICS_H

/*
 * Process resource metrics: CPU time, RSS/virtual memory and wall clock.
 *
 * Ownership / thread-safety:
 *  - Every function writes only into caller-supplied storage. No heap
 *    allocation is performed, so buffers and structs stay owned by the
 *    caller (stack or embedded in a longer-lived object).
 *  - The API keeps no global mutable state; all scratch data lives on the
 *    stack. It is therefore safe to call from any thread, including
 *    concurrently, as long as distinct output objects are used.
 *  - ej_metrics_format_json() follows snprintf() semantics: the return value
 *    is the number of bytes needed (excluding the NUL) even when truncated.
 *    Callers should treat a return >= cap as truncation. NULL/0 output is
 *    accepted for sizing.
 *  - All time values are unsigned and monotonic where applicable; counters
 *    saturate instead of wrapping on subtraction.
 */

#include <stddef.h>

typedef struct {
    int pid;
    int threads;              /* 0 if unknown */
    unsigned long long rss_kb;       /* current RSS, KiB */
    unsigned long long peak_rss_kb;  /* ru_maxrss normalized to KiB */
    unsigned long long vm_kb;        /* virtual size, KiB */
    unsigned long long cpu_user_ms;  /* process user CPU, ms */
    unsigned long long cpu_sys_ms;   /* process system CPU, ms */
    unsigned long long wall_ms;      /* CLOCK_MONOTONIC, ms since boot */
} ej_metrics;

typedef struct {
    unsigned long long wall_ms;      /* elapsed wall time */
    unsigned long long cpu_ms;       /* user+sys elapsed */
    long long rss_delta_kb;
    unsigned long long peak_rss_kb;
    unsigned long long rss_kb;       /* at end */
} ej_metrics_delta;

typedef struct { ej_metrics start; } ej_metrics_scope;

/* Sample the current process. Zero-fills *out first.
 * Returns 0 if at least one source (getrusage or CLOCK_MONOTONIC) worked;
 * -1 only if nothing usable could be read (or out is NULL). /proc being
 * unavailable is not fatal: affected fields are left 0. */
int  ej_metrics_read(ej_metrics *out);

/* Compute elapsed values. A NULL "before" is treated as a zeroed snapshot;
 * a NULL "after" or NULL "out" fails with -1 (out is still zeroed when
 * non-NULL). Differences of counters saturate at 0. */
int  ej_metrics_diff(const ej_metrics *before, const ej_metrics *after, ej_metrics_delta *out);

/* One-line JSON, e.g.
 * {"pid":1,"threads":1,"rss_kb":2,...,"wall_ms":3}
 * NULL m is treated as a zeroed snapshot. Returns needed/written bytes
 * (snprintf semantics), or -1 on formatting failure. */
int  ej_metrics_format_json(const ej_metrics *m, char *buf, size_t cap);

/* CLOCK_MONOTONIC in milliseconds since boot; 0 if unavailable. */
unsigned long long ej_metrics_now_ms(void);

/* Convenience scope: begin samples before, end samples after and diffs.
 * NULL out is ignored; a NULL scope zero-fills the delta. */
void ej_metrics_scope_begin(ej_metrics_scope *s);
void ej_metrics_scope_end(const ej_metrics_scope *s, ej_metrics_delta *out);

#endif /* METRICS_H */
