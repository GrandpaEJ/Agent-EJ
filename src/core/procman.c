#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "procman.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PROCMAN_STAT_MAX 4096
#define PROCMAN_STATUS_MAX 4096
#define PROCMAN_CMDLINE_READ 1024

static unsigned long long add_sat(unsigned long long a, unsigned long long b)
{ return a > ULLONG_MAX - b ? ULLONG_MAX : a + b; }

static unsigned long long mul_sat(unsigned long long a, unsigned long long b)
{ return b && a > ULLONG_MAX / b ? ULLONG_MAX : a * b; }

/* Bounded read of a small /proc file. Returns bytes read, or -1 with errno. */
static int read_small(const char *path, char *buf, size_t cap)
{
    if (!path || !buf || cap < 2) { errno = EINVAL; return -1; }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t n = 0;
    while (n + 1 < cap) {
        ssize_t r = read(fd, buf + n, cap - n - 1);
        if (r < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    buf[n] = '\0';
    return (int)n;
}

/* First non-negative integer on a status line; used for Uid and VmRSS. */
static int first_num(const char *s, unsigned long long *out)
{
    char *end;
    while (*s == ' ' || *s == '\t') s++;
    if (*s < '0' || *s > '9') return -1;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 10);
    if (end == s || errno == ERANGE) return -1;
    *out = v;
    return 0;
}

int procman_parse_stat(const char *line, proc_info *out)
{
    if (!line || !out) { errno = EINVAL; return -1; }
    memset(out, 0, sizeof(*out));
    out->uid = -1;

    const char *l = strchr(line, '(');
    const char *r = strrchr(line, ')');
    if (!l || !r || r <= l) goto bad;
    size_t name_len = (size_t)(r - l - 1);
    if (name_len >= sizeof(out->name)) name_len = sizeof(out->name) - 1;
    memcpy(out->name, l + 1, name_len);
    out->name[name_len] = '\0';

    char *end = NULL;
    errno = 0;
    long pid = strtol(line, &end, 10);
    if (end == line || errno == ERANGE || pid <= 0 || pid > INT_MAX) goto bad;
    while (*end == ' ' || *end == '\t') end++;
    if (end != l) goto bad;
    out->pid = (int)pid;

    /* Fields 3..24 follow the last ')': state, ppid, ..., utime, stime, ...,
     * vsize, rss. Only the fields used below are kept. */
    unsigned long long tok[22];
    const char *p = r + 1;
    for (int i = 0; i < 22; i++) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '\n') goto bad;
        const char *start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
        if (i == 0) {
            if (!((*start >= 'A' && *start <= 'Z') ||
                  (*start >= 'a' && *start <= 'z'))) goto bad;
            out->state = *start;
            continue;
        }
        errno = 0;
        unsigned long long v = strtoull(start, &end, 10);
        if (end != p || errno == ERANGE) goto bad;
        tok[i] = v;
    }

    if (tok[1] > INT_MAX) goto bad;
    out->ppid = (int)tok[1];

    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) hz = 100;
    unsigned long long ticks = add_sat(tok[11], tok[12]);
    unsigned long long whole = ticks / (unsigned long long)hz;
    unsigned long long base = whole > ULLONG_MAX / 1000 ? ULLONG_MAX : whole * 1000;
    out->cpu_ms = base == ULLONG_MAX
        ? ULLONG_MAX
        : add_sat(base, (ticks % (unsigned long long)hz) * 1000 /
                         (unsigned long long)hz);

    long page_kb = sysconf(_SC_PAGESIZE) / 1024;
    if (page_kb <= 0) page_kb = 4;
    out->rss_kb = mul_sat(tok[21], (unsigned long long)page_kb);
    out->vsz_kb = tok[20] / 1024;
    return 0;

bad:
    memset(out, 0, sizeof(*out));
    out->uid = -1;
    errno = EIO;
    return -1;
}

static void parse_status(const char *buf, proc_info *out)
{
    const char *p = buf;
    while (p && *p) {
        if (strncmp(p, "Uid:", 4) == 0) {
            unsigned long long v;
            if (first_num(p + 4, &v) == 0 && v <= INT_MAX) out->uid = (int)v;
        } else if (strncmp(p, "VmRSS:", 6) == 0 && out->rss_kb == 0) {
            unsigned long long v;
            if (first_num(p + 6, &v) == 0) out->rss_kb = v;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
}

static void read_cmdline(int pid, proc_info *out)
{
    char path[32], buf[PROCMAN_CMDLINE_READ];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    int n = read_small(path, buf, sizeof(buf));
    if (n <= 0) return;
    size_t len = (size_t)n;
    if (len >= sizeof(out->cmdline)) len = sizeof(out->cmdline) - 1;
    for (size_t i = 0; i < len; i++)
        out->cmdline[i] = buf[i] == '\0' ? ' ' : buf[i];
    while (len && out->cmdline[len - 1] == ' ') len--;
    out->cmdline[len] = '\0';
}

static int read_proc(int pid, proc_info *out)
{
    char path[32], buf[PROCMAN_STATUS_MAX];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    int n = read_small(path, buf, sizeof(buf));
    if (n <= 0) {
        if (n == 0) errno = EIO;
        return -1;
    }
    if (procman_parse_stat(buf, out) != 0) return -1;

    snprintf(path, sizeof(path), "/proc/%d/status", pid);
    n = read_small(path, buf, sizeof(buf));
    if (n > 0) parse_status(buf, out);
    read_cmdline(pid, out);
    return 0;
}

int procman_get(int pid, proc_info *out)
{
    if (pid <= 0 || !out) { errno = EINVAL; return -1; }
    return read_proc(pid, out);
}

static int pid_from_name(const char *s)
{
    if (!s || !*s) return 0;
    unsigned long v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return 0;
        unsigned d = (unsigned)(*s - '0');
        if (v > ((unsigned long)INT_MAX - d) / 10) return 0;
        v = v * 10 + d;
    }
    return v ? (int)v : 0;
}

int procman_scan(procman_visit_fn fn, void *ctx)
{
    DIR *dir = opendir("/proc");
    if (!dir) return -1;
    struct dirent *ent;
    int scanned = 0;
    while (scanned < PROCMAN_MAX_PROC && (ent = readdir(dir)) != NULL) {
        int pid = pid_from_name(ent->d_name);
        if (pid <= 0) continue;
        scanned++;
        proc_info info;
        if (read_proc(pid, &info) != 0) continue;
        if (fn && fn(&info, ctx) != 0) break;
    }
    closedir(dir);
    return 0;
}

int procman_count(void)
{
    DIR *dir = opendir("/proc");
    if (!dir) return 0;
    struct dirent *ent;
    int count = 0;
    while (count < PROCMAN_MAX_PROC && (ent = readdir(dir)) != NULL) {
        if (pid_from_name(ent->d_name) > 0) count++;
    }
    closedir(dir);
    return count;
}

static int rss_less(const proc_info *a, const proc_info *b)
{
    if (a->rss_kb != b->rss_kb) return a->rss_kb < b->rss_kb;
    return a->pid > b->pid;
}

typedef struct { proc_info *out; int max; int n; } list_state;

static int list_visit(const proc_info *info, void *ctx)
{
    list_state *st = ctx;
    if (st->n < st->max) {
        st->out[st->n++] = *info;
        return 0;
    }
    int worst = 0;
    for (int i = 1; i < st->max; i++)
        if (rss_less(&st->out[i], &st->out[worst])) worst = i;
    if (rss_less(&st->out[worst], info)) st->out[worst] = *info;
    return 0;
}

static int cmp_rss(const void *a, const void *b)
{
    const proc_info *x = a, *y = b;
    return rss_less(x, y) ? 1 : rss_less(y, x) ? -1 : 0;
}

int procman_list(proc_info *out, int max, int *count)
{
    if (count) *count = 0;
    if (!out || max <= 0) {
        errno = EINVAL;
        return -1;
    }
    if (max > PROCMAN_MAX_PROC) max = PROCMAN_MAX_PROC;
    list_state st = { out, max, 0 };
    if (procman_scan(list_visit, &st) != 0) return -1;
    qsort(out, (size_t)st.n, sizeof(*out), cmp_rss);
    if (count) *count = st.n;
    return 0;
}

int procman_kill(int pid, int sig)
{
    if (pid <= 1 || sig < 0) { errno = EINVAL; return -1; }
    if (pid == (int)getpid()) { errno = EPERM; return -1; }
    return kill(pid, sig);
}
