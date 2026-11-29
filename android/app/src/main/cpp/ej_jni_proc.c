/* Native process manager: list, inspect and signal /proc entries.
 *
 * Output follows the proc_list tool conventions: a JSON object on success and
 * "-1\t<detail>" on failure.  JSON is built locally because libejcore does not
 * link cJSON; names and cmdlines are escaped into a bounded buffer. */
#include "ej_jni_util.h"
#include "procman.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PROC_UI_MAX 512
#define PROC_JSON_MAX (4u * 1024u * 1024u)

enum { SORT_RSS, SORT_CPU, SORT_PID };
/* Copy a nullable JNI string into a stack buffer (NULL -> "").  Returns 0 on
 * success, -1 when the VM cannot give UTF chars or the value does not fit. */
static int jstr_copy(JNIEnv *env, jstring js, char *buf, size_t cap) {
    buf[0] = '\0';
    if (!js) return 0;
    const char *s = (*env)->GetStringUTFChars(env, js, NULL);
    if (!s) return -1;
    size_t n = strlen(s);
    if (n >= cap) {
        (*env)->ReleaseStringUTFChars(env, js, s);
        return -1;
    }
    memcpy(buf, s, n + 1);
    (*env)->ReleaseStringUTFChars(env, js, s);
    return 0;
}
/* Small growable JSON writer; oom is sticky and checked once at the end. */
typedef struct { char *buf; size_t len, cap; int oom; } jb;

static void jb_put(jb *b, const char *s, size_t n) {
    if (b->oom || n > PROC_JSON_MAX - 1 - b->len) { b->oom = 1; return; }
    size_t need = b->len + n + 1;
    if (need > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (cap < need) cap = cap < PROC_JSON_MAX / 2 ? cap * 2 : PROC_JSON_MAX;
        char *p = realloc(b->buf, cap);
        if (!p) { b->oom = 1; return; }
        b->buf = p; b->cap = cap;
    }
    memcpy(b->buf + b->len, s, n);
    b->len += n; b->buf[b->len] = '\0';
}

#define JB_LIT(b, s) jb_put((b), (s), sizeof(s) - 1)
/* Quote and escape one string: ", \ and C0 controls are made JSON-safe. */
static void jb_jstr(jb *b, const char *s) {
    JB_LIT(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        char esc[8];
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            esc[0] = '\\'; esc[1] = (char)c; jb_put(b, esc, 2);
        } else if (c == '\b' || c == '\f' || c == '\n' || c == '\r' || c == '\t') {
            const char *e = c == '\b' ? "\\b" : c == '\f' ? "\\f" :
                            c == '\n' ? "\\n" : c == '\r' ? "\\r" : "\\t";
            jb_put(b, e, 2);
        } else if (c < 0x20) {
            snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
            jb_put(b, esc, 6);
        } else {
            jb_put(b, (const char *)p, 1);
        }
    }
    JB_LIT(b, "\"");
}

static void jb_num(jb *b, long long v) {
    char n[24]; int k = snprintf(n, sizeof(n), "%lld", v);
    if (k > 0) jb_put(b, n, (size_t)k);
}
static void jb_unum(jb *b, unsigned long long v) {
    char n[24]; int k = snprintf(n, sizeof(n), "%llu", v);
    if (k > 0) jb_put(b, n, (size_t)k);
}

static int sort_from(const char *s) {
    if (!s || !*s || strcmp(s, "rss") == 0) return SORT_RSS;
    if (strcmp(s, "cpu") == 0) return SORT_CPU;
    if (strcmp(s, "pid") == 0) return SORT_PID;
    return -1;
}

static const char *sort_name(int sort) {
    return sort == SORT_CPU ? "cpu" : sort == SORT_PID ? "pid" : "rss";
}

/* True when a is ranked before b.  Ties on rss/cpu prefer the lower pid. */
static int better(const proc_info *a, const proc_info *b, int sort) {
    if (sort == SORT_CPU && a->cpu_ms != b->cpu_ms) return a->cpu_ms > b->cpu_ms;
    if (sort == SORT_PID) return a->pid < b->pid;
    if (sort == SORT_RSS && a->rss_kb != b->rss_kb) return a->rss_kb > b->rss_kb;
    return a->pid < b->pid;
}

static int cmp_rss(const void *a, const void *b)
{ return better(a, b, SORT_RSS) ? -1 : better(b, a, SORT_RSS) ? 1 : 0; }
static int cmp_cpu(const void *a, const void *b)
{ return better(a, b, SORT_CPU) ? -1 : better(b, a, SORT_CPU) ? 1 : 0; }
static int cmp_pid(const void *a, const void *b)
{ return better(a, b, SORT_PID) ? -1 : better(b, a, SORT_PID) ? 1 : 0; }

static int lower_ascii(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* Case-insensitive substring match; an empty needle matches everything. */
static int contains_ci(const char *hay, const char *needle) {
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

static int collect_visit(const proc_info *info, void *ctx) {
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

/* Emit the shared entry fields (without the surrounding braces). */
static void proc_fields(jb *b, const proc_info *p) {
    char st[2] = { p->state ? p->state : '?', '\0' };
    JB_LIT(b, "\"pid\":");      jb_num(b, p->pid);
    JB_LIT(b, ",\"ppid\":");    jb_num(b, p->ppid);
    JB_LIT(b, ",\"uid\":");     jb_num(b, p->uid);
    JB_LIT(b, ",\"state\":");   jb_jstr(b, st);
    JB_LIT(b, ",\"rss_kb\":");  jb_unum(b, p->rss_kb);
    JB_LIT(b, ",\"vsz_kb\":");  jb_unum(b, p->vsz_kb);
    JB_LIT(b, ",\"cpu_ms\":");  jb_unum(b, p->cpu_ms);
    JB_LIT(b, ",\"name\":");    jb_jstr(b, p->name);
    JB_LIT(b, ",\"cmdline\":"); jb_jstr(b, p->cmdline);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_procList(JNIEnv *env, jobject thiz, jstring jsort,
                                         jint jlimit, jstring jfilter) {
    (void)thiz;
    char sort_s[8], filter[129], msg[128];
    if (jstr_copy(env, jsort, sort_s, sizeof(sort_s)) != 0)
        return ej_jresult(env, -1, "sort too long");
    if (jstr_copy(env, jfilter, filter, sizeof(filter)) != 0)
        return ej_jresult(env, -1, "filter too long (max 128)");
    int sort = sort_from(sort_s);
    if (sort < 0)
        return ej_jresult(env, -1, "sort must be rss, cpu or pid");
    int limit = jlimit <= 0 ? 50 : jlimit > PROC_UI_MAX ? PROC_UI_MAX : (int)jlimit;

    proc_info *items = malloc((size_t)limit * sizeof(*items));
    if (!items) return ej_jresult(env, -1, "out of memory");
    collect_ctx c = { items, 0, limit, sort, 0, filter };
    if (procman_scan(collect_visit, &c) != 0) {
        int err = errno;
        free(items);
        snprintf(msg, sizeof(msg), "cannot scan /proc: %s", strerror(err));
        return ej_jresult(env, -1, msg);
    }

    if (sort == SORT_CPU) qsort(items, (size_t)c.n, sizeof(*items), cmp_cpu);
    else if (sort == SORT_PID) qsort(items, (size_t)c.n, sizeof(*items), cmp_pid);
    else qsort(items, (size_t)c.n, sizeof(*items), cmp_rss);

    jb b = { 0 };
    JB_LIT(&b, "{\"status\":0,\"count\":");   jb_num(&b, c.n);
    JB_LIT(&b, ",\"total\":");                jb_num(&b, c.total);
    JB_LIT(&b, ",\"sort\":");                 jb_jstr(&b, sort_name(sort));
    JB_LIT(&b, ",\"limit\":");                jb_num(&b, limit);
    JB_LIT(&b, ",\"filter\":");               jb_jstr(&b, filter);
    JB_LIT(&b, ",\"truncated\":");            jb_put(&b, c.total > c.n ? "true" : "false", c.total > c.n ? 4 : 5);
    JB_LIT(&b, ",\"processes\":[");
    for (int i = 0; i < c.n; i++) {
        if (i) JB_LIT(&b, ",");
        JB_LIT(&b, "{"); proc_fields(&b, &items[i]); JB_LIT(&b, "}");
    }
    JB_LIT(&b, "]}");
    free(items);
    jstring out = b.oom ? ej_jresult(env, -1, "out of memory")
                        : ej_jstr(env, b.buf);
    free(b.buf);
    return out;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_procInfo(JNIEnv *env, jobject thiz, jint jpid) {
    (void)thiz;
    char msg[160];
    if (jpid < 1)
        return ej_jresult(env, -1, "pid must be a positive integer");
    proc_info p;
    if (procman_get((int)jpid, &p) != 0) {
        int err = errno;
        snprintf(msg, sizeof(msg), "cannot inspect process %d: %s",
                 (int)jpid, strerror(err));
        return ej_jresult(env, -1, msg);
    }

    jb b = { 0 };
    JB_LIT(&b, "{\"status\":0,");
    proc_fields(&b, &p);
    JB_LIT(&b, "}");
    jstring out = b.oom ? ej_jresult(env, -1, "out of memory")
                        : ej_jstr(env, b.buf);
    free(b.buf);
    return out;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_procKill(JNIEnv *env, jobject thiz, jint jpid,
                                         jint jsig, jboolean jforce) {
    (void)thiz;
    int pid = (int)jpid;
    if (pid <= 0)
        return ej_jresult(env, -1, "pid must be a positive integer");
    int sig = jsig < 0 ? 0 : jsig > 64 ? 64 : (int)jsig;
    int force = jforce != 0;
    if (pid == (int)getpid())
        return ej_jresult(env, -1, "refusing to kill the calling process");
    if (pid == 1 && !force)
        return ej_jresult(env, -1, "refusing to kill pid 1 without force");

    errno = 0;
    int rc = pid == 1 ? kill(pid, sig) : procman_kill(pid, sig);
    if (rc != 0) {
        int err = errno;
        char msg[160];
        snprintf(msg, sizeof(msg), "kill failed (pid %d): %s", pid, strerror(err));
        return ej_jresult(env, -1, msg);
    }
    return ej_jstr(env, "0");
}
