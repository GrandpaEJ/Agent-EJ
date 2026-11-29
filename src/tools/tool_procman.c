/*
 * Native process tools: proc_list, proc_info and proc_kill.
 *
 * Registration (applied by the dispatcher owner, not this file):
 *   tools_internal.h:  char *execute_proc_list(cJSON *);
 *                      char *execute_proc_info(cJSON *);
 *                      char *execute_proc_kill(cJSON *);
 *   tool_exec_ext.c:   { "proc_list", execute_proc_list },
 *                      { "proc_info", execute_proc_info },
 *                      { "proc_kill", execute_proc_kill },
 *   tool_schema_extra.c: one schema object per tool.
 *
 * All success objects carry the numeric "status": 0; errors carry
 * "status": 1, an optional "errno" and a human-readable "error".
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "tools_internal.h"
#include "procman.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { PROC_SORT_RSS = 0, PROC_SORT_CPU = 1, PROC_SORT_PID = 2 };

static char *fail_msg(int err, const char *msg)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddNumberToObject(o, "status", 1);
    if (err) cJSON_AddNumberToObject(o, "errno", err);
    cJSON_AddStringToObject(o, "error", msg ? msg : "procman failed");
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

static char *fail_errno(int err, const char *what, int pid)
{
    char msg[192];
    if (pid > 0) snprintf(msg, sizeof(msg), "%s (pid %d): %s", what, pid, strerror(err));
    else snprintf(msg, sizeof(msg), "%s: %s", what, strerror(err));
    return fail_msg(err, msg);
}

static char *take_json(cJSON *o)
{
    if (!o) return NULL;
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

static int arg_int(cJSON *args, const char *name, int def, int lo, int hi)
{
    cJSON *v = cJSON_GetObjectItem(args, name);
    if (!v || !cJSON_IsNumber(v)) return def;
    double d = v->valuedouble;
    if (d != d) return def;             /* NaN */
    if (d <= (double)lo) return lo;
    if (d >= (double)hi) return hi;
    return (int)d;
}

static int arg_bool(cJSON *args, const char *name)
{
    cJSON *v = cJSON_GetObjectItem(args, name);
    if (!v) return 0;
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v) ? 1 : 0;
    if (cJSON_IsNumber(v)) return v->valuedouble != 0.0;
    if (cJSON_IsString(v) && v->valuestring)
        return strcmp(v->valuestring, "true") == 0 ||
               strcmp(v->valuestring, "1") == 0;
    return 0;
}

static const char *arg_str(cJSON *args, const char *name)
{
    cJSON *v = cJSON_GetObjectItem(args, name);
    return v && cJSON_IsString(v) ? v->valuestring : NULL;
}

static int get_pid(cJSON *args, int *pid)
{
    cJSON *v = cJSON_GetObjectItem(args, "pid");
    if (!v || !cJSON_IsNumber(v)) return -1;
    double d = v->valuedouble;
    if (!(d >= 1.0 && d <= (double)INT_MAX)) return -1;
    int p = (int)d;
    if ((double)p != d) return -1;
    *pid = p;
    return 0;
}

static int get_signal(cJSON *args, int *sig)
{
    cJSON *v = cJSON_GetObjectItem(args, "signal");
    if (!v) { *sig = SIGTERM; return 0; }
    if (!cJSON_IsNumber(v)) return -1;
    double d = v->valuedouble;
    if (!(d >= 0.0 && d <= 64.0)) return -1;
    int s = (int)d;
    if ((double)s != d) return -1;
    *sig = s;
    return 0;
}

static void sanitize(const char *in, char *out, size_t cap)
{
    size_t j = 0;
    if (!cap) return;
    for (; in && *in && j + 1 < cap; in++) {
        unsigned char c = (unsigned char)*in;
        out[j++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
    }
    out[j] = '\0';
}

static cJSON *proc_json(const proc_info *p)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    char name[PROCMAN_NAME_MAX], cmd[PROCMAN_CMDLINE_MAX], state[2];
    sanitize(p->name, name, sizeof(name));
    sanitize(p->cmdline, cmd, sizeof(cmd));
    state[0] = p->state ? p->state : '?'; state[1] = '\0';
    cJSON_AddNumberToObject(o, "pid", p->pid);
    cJSON_AddNumberToObject(o, "ppid", p->ppid);
    cJSON_AddNumberToObject(o, "uid", p->uid);
    cJSON_AddStringToObject(o, "state", state);
    cJSON_AddNumberToObject(o, "state_code", (unsigned char)state[0]);
    cJSON_AddNumberToObject(o, "rss_kb", (double)p->rss_kb);
    cJSON_AddNumberToObject(o, "vsz_kb", (double)p->vsz_kb);
    cJSON_AddNumberToObject(o, "cpu_ms", (double)p->cpu_ms);
    cJSON_AddStringToObject(o, "name", name);
    cJSON_AddStringToObject(o, "cmdline", cmd);
    return o;
}

static int sort_from(const char *s)
{
    if (!s || !*s || strcmp(s, "rss") == 0) return PROC_SORT_RSS;
    if (strcmp(s, "cpu") == 0) return PROC_SORT_CPU;
    if (strcmp(s, "pid") == 0) return PROC_SORT_PID;
    return -1;
}

static const char *sort_name(int sort)
{
    return sort == PROC_SORT_CPU ? "cpu" : sort == PROC_SORT_PID ? "pid" : "rss";
}

/* True when a is ranked before b. Ties on rss/cpu prefer the lower pid. */
static int better(const proc_info *a, const proc_info *b, int sort)
{
    if (sort == PROC_SORT_CPU && a->cpu_ms != b->cpu_ms) return a->cpu_ms > b->cpu_ms;
    if (sort == PROC_SORT_PID) return a->pid < b->pid;
    if (sort == PROC_SORT_RSS && a->rss_kb != b->rss_kb) return a->rss_kb > b->rss_kb;
    return a->pid < b->pid;
}

static int cmp_rss(const void *a, const void *b)
{ return better(a, b, PROC_SORT_RSS) ? -1 : better(b, a, PROC_SORT_RSS) ? 1 : 0; }
static int cmp_cpu(const void *a, const void *b)
{ return better(a, b, PROC_SORT_CPU) ? -1 : better(b, a, PROC_SORT_CPU) ? 1 : 0; }
static int cmp_pid(const void *a, const void *b)
{ return better(a, b, PROC_SORT_PID) ? -1 : better(b, a, PROC_SORT_PID) ? 1 : 0; }

static int lower_ascii(int c)
{ return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int contains_ci(const char *hay, const char *needle)
{
    if (!needle || !*needle) return 1;
    for (; *hay; hay++) {
        const char *h = hay, *n = needle;
        while (*h && *n && lower_ascii((unsigned char)*h) ==
                             lower_ascii((unsigned char)*n)) { h++; n++; }
        if (!*n) return 1;
    }
    return 0;
}

typedef struct { proc_info *items; int n, cap, sort, total; const char *filter; } collect_ctx;

static int collect_visit(const proc_info *info, void *ctx)
{
    collect_ctx *c = ctx;
    if (c->filter && *c->filter &&
        !contains_ci(info->name, c->filter) &&
        !contains_ci(info->cmdline, c->filter)) return 0;
    c->total++;
    if (c->n < c->cap) { c->items[c->n++] = *info; return 0; }
    int worst = 0;
    for (int i = 1; i < c->cap; i++)
        if (better(&c->items[worst], &c->items[i], c->sort)) worst = i;
    if (better(info, &c->items[worst], c->sort)) c->items[worst] = *info;
    return 0;
}

char *execute_proc_list(cJSON *args)
{
    int sort = sort_from(arg_str(args, "sort"));
    if (sort < 0) return fail_msg(EINVAL, "sort must be rss, cpu or pid");
    const char *filter = arg_str(args, "filter");
    if (filter && strlen(filter) > 128)
        return fail_msg(EINVAL, "filter too long (max 128)");
    int limit = arg_int(args, "limit", 50, 1, 1000);

    proc_info *items = malloc((size_t)limit * sizeof(*items));
    if (!items) return fail_msg(ENOMEM, "out of memory");
    collect_ctx c = { items, 0, limit, sort, 0, filter };
    if (procman_scan(collect_visit, &c) != 0) {
        int err = errno;
        free(items);
        return fail_errno(err, "cannot scan /proc", 0);
    }

    if (sort == PROC_SORT_CPU) qsort(items, (size_t)c.n, sizeof(*items), cmp_cpu);
    else if (sort == PROC_SORT_PID) qsort(items, (size_t)c.n, sizeof(*items), cmp_pid);
    else qsort(items, (size_t)c.n, sizeof(*items), cmp_rss);

    cJSON *root = cJSON_CreateObject(), *arr = cJSON_CreateArray();
    if (!root || !arr) {
        cJSON_Delete(root); cJSON_Delete(arr); free(items);
        return fail_msg(ENOMEM, "out of memory");
    }
    int emitted = 0;
    for (int i = 0; i < c.n; i++) {
        cJSON *entry = proc_json(&items[i]);
        if (!entry) break;
        if (!cJSON_AddItemToArray(arr, entry)) { cJSON_Delete(entry); break; }
        emitted++;
    }
    cJSON_AddNumberToObject(root, "status", 0);
    cJSON_AddNumberToObject(root, "count", emitted);
    cJSON_AddNumberToObject(root, "total", c.total);
    cJSON_AddStringToObject(root, "sort", sort_name(sort));
    cJSON_AddNumberToObject(root, "limit", limit);
    cJSON_AddStringToObject(root, "filter", filter ? filter : "");
    cJSON_AddBoolToObject(root, "truncated", c.total > emitted);
    cJSON_AddItemToObject(root, "processes", arr);
    free(items);
    return take_json(root);
}

char *execute_proc_info(cJSON *args)
{
    int pid;
    if (get_pid(args, &pid) != 0)
        return fail_msg(EINVAL, "pid must be a positive integer");
    proc_info info;
    if (procman_get(pid, &info) != 0)
        return fail_errno(errno, "cannot inspect process", pid);
    cJSON *o = proc_json(&info);
    if (!o) return fail_msg(ENOMEM, "out of memory");
    cJSON_AddNumberToObject(o, "status", 0);
    return take_json(o);
}

char *execute_proc_kill(cJSON *args)
{
    int pid, sig;
    if (get_pid(args, &pid) != 0)
        return fail_msg(EINVAL, "pid must be a positive integer");
    if (get_signal(args, &sig) != 0)
        return fail_msg(EINVAL, "signal must be an integer from 0 to 64");
    int force = arg_bool(args, "force");
    if (pid == (int)getpid())
        return fail_msg(EPERM, "refusing to kill the calling process");
    if (pid == 1 && !force)
        return fail_msg(EPERM, "refusing to kill pid 1 without force");

    errno = 0;
    int rc = pid == 1 ? kill(pid, sig) : procman_kill(pid, sig);
    if (rc != 0) return fail_errno(errno, "kill failed", pid);

    cJSON *o = cJSON_CreateObject();
    if (!o) return fail_msg(ENOMEM, "out of memory");
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddBoolToObject(o, "killed", sig != 0);
    cJSON_AddNumberToObject(o, "pid", pid);
    cJSON_AddNumberToObject(o, "signal", sig);
    return take_json(o);
}
