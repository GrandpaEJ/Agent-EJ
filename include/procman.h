#ifndef EJ_PROCMAN_H
#define EJ_PROCMAN_H

/*
 * Native process manager for Linux and Android/bionic.
 *
 * Everything is derived from /proc with bounded, allocation-free reads:
 *   /proc/<pid>/stat     pid, comm, state, ppid, utime/stime, vsize, rss
 *   /proc/<pid>/status   Uid and VmRSS fallback
 *   /proc/<pid>/cmdline  NUL-separated argv, flattened to spaces
 *
 * No shell and no external dependency is used. procman_list()/procman_scan()
 * scan the /proc directory exactly once per call; entries that disappear or
 * carry malformed stat data are silently skipped. Kernel threads are kept and
 * report an empty cmdline. At most PROCMAN_MAX_PROC processes are considered.
 *
 * procman_kill() refuses pid <= 1 and the calling process (errno = EINVAL or
 * EPERM). The tool layer may bypass the pid 1 guard with an explicit "force"
 * argument, but never the self-kill guard. All functions are thread-safe: no
 * global mutable state is used.
 */

#include <stddef.h>

#define PROCMAN_MAX_PROC 8192
#define PROCMAN_NAME_MAX 64
#define PROCMAN_CMDLINE_MAX 256

typedef struct {
    int pid;
    int ppid;
    int uid;                            /* -1 when /proc/<pid>/status is unreadable */
    char state;                         /* R, S, D, Z, T, ... */
    unsigned long long rss_kb;          /* resident pages (status VmRSS fallback) */
    unsigned long long vsz_kb;          /* virtual size in KiB */
    unsigned long long cpu_ms;          /* utime + stime, converted with _SC_CLK_TCK */
    char name[PROCMAN_NAME_MAX];        /* comm, may contain spaces or ')' */
    char cmdline[PROCMAN_CMDLINE_MAX];  /* argv joined with spaces, "" if unavailable */
} proc_info;

/* Fill at most max entries, sorted by rss_kb descending (pid ascending ties).
 * *count receives the number written. Returns 0 on success, -1 with errno set
 * for a NULL/empty output buffer or an unreadable /proc. */
int procman_list(proc_info *out, int max, int *count);

/* Inspect one pid. Returns 0 on success, -1 with errno set (EINVAL for a bad
 * pid, ENOENT/ESRCH for a vanished process, EIO for malformed stat data). */
int procman_get(int pid, proc_info *out);

/* send sig to pid. Returns 0 on success, -1 with errno from kill(2).
 * pid <= 1 is rejected (EINVAL); the calling process is rejected (EPERM). */
int procman_kill(int pid, int sig);

/* Number of numeric /proc entries visible now, capped at PROCMAN_MAX_PROC.
 * Returns 0 when /proc cannot be opened. */
int procman_count(void);

/* Single-pass visitor used by proc_list filters. fn is called for every
 * parseable process; a non-zero return stops the scan early. Returns 0 on
 * success, -1 if /proc cannot be opened. */
typedef int (*procman_visit_fn)(const proc_info *info, void *ctx);
int procman_scan(procman_visit_fn fn, void *ctx);

/* Parse one /proc/<pid>/stat line (stat-derived fields only: uid = -1 and
 * cmdline empty). Parsing starts after the LAST ')' so comm may contain spaces
 * and parentheses. Exposed for tests and diagnostic callers. */
int procman_parse_stat(const char *line, proc_info *out);

#endif /* EJ_PROCMAN_H */
