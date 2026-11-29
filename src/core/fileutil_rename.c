/*
 * fileutil_rename.c — literal find/replace batch renaming with numbering.
 *
 * Names are composed as prefix + replaced-base + suffix, then %d/%0Nd is
 * expanded.  A directory batch is planned first: if any target already
 * exists (including a target that is another source) or two names collide,
 * the whole batch is skipped without touching the filesystem.  Otherwise
 * sources move to unique temporary names and then to their targets, so no
 * file is ever overwritten.
 */
#include "fileutil.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FU_PATH 4096
#define FU_NAME 255
#define FU_MAX_ENTRIES 4096
#define FU_MAX_DEPTH 64
#define FU_MAX_CHANGES 512

typedef struct { char **v; size_t n, cap; } names;
typedef struct {
    fu_json *j; fu_rename_stats *st;
    const char *pat, *rep, *pre, *suf;
    int num, dry, rec, trunc;
    unsigned long changes;
} ctx;
typedef struct { char *src, *dst, *tmp; int state; } plan;

static int join_path(const char *dir, const char *name, char *out, size_t cap) {
    size_t n = strlen(dir);
    int r = snprintf(out, cap, "%s%s%s", dir, (n && dir[n - 1] == '/') ? "" : "/", name);
    return (r > 0 && (size_t)r < cap) ? 0 : -1;
}

static int put(char *out, size_t cap, size_t *o, const char *s, size_t n) {
    if (n >= cap - *o) return -1;
    memcpy(out + *o, s, n); *o += n;
    return 0;
}

static int replace_all(const char *src, const char *pat, const char *rep,
                       char *out, size_t cap) {
    size_t o = 0, pl = (pat && *pat) ? strlen(pat) : 0;
    if (!pl) { int n = snprintf(out, cap, "%s", src); return n < 0 || (size_t)n >= cap ? -1 : 0; }
    if (!rep) rep = "";
    for (const char *p = src; *p; ) {
        const char *hit = strstr(p, pat);
        size_t n = hit ? (size_t)(hit - p) : strlen(p);
        if (put(out, cap, &o, p, n)) return -1;
        if (!hit) break;
        if (put(out, cap, &o, rep, strlen(rep))) return -1;
        p = hit + pl;
    }
    out[o] = 0;
    return 0;
}

/* Expand %d / %0Nd; %% is a literal percent; malformed specs stay literal. */
static int expand_num(const char *tpl, int num, char *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; tpl[i]; ) {
        if (tpl[i] != '%') { if (put(out, cap, &o, tpl + i++, 1)) return -1; continue; }
        if (tpl[i + 1] == '%') { if (put(out, cap, &o, "%", 1)) return -1; i += 2; continue; }
        size_t k = i + 1; int zero = 0, width = 0;
        if (tpl[k] == '0') { zero = 1; k++; }
        while (tpl[k] >= '0' && tpl[k] <= '9') { if (width < 100) width = width * 10 + (tpl[k] - '0'); k++; }
        if (tpl[k] != 'd') { if (put(out, cap, &o, tpl + i++, 1)) return -1; continue; }
        char nb[32]; int nl = snprintf(nb, sizeof(nb), "%d", num);
        if (nl < 0) return -1;
        for (int p = nl; p < width; p++) if (put(out, cap, &o, zero ? "0" : " ", 1)) return -1;
        if (put(out, cap, &o, nb, (size_t)nl)) return -1;
        i = k + 1;
    }
    out[o] = 0; return 0;
}

static int make_target(const ctx *c, const char *dir, const char *name,
                       char *full, size_t cap, char *new_name, size_t ncap) {
    char body[512], tmpl[1024];
    if (replace_all(name, c->pat, c->rep, body, sizeof(body))) return -1;
    size_t slen = strlen(body); char *ext = body + slen;
    char *dot = strrchr(body, '.');
    if (dot && dot != body && dot[1]) { slen = (size_t)(dot - body); ext = dot; }
    int n = snprintf(tmpl, sizeof(tmpl), "%s%.*s%s", c->pre, (int)slen, body, c->suf);
    if (n < 0 || (size_t)n >= sizeof(tmpl)) return -1;
    if (expand_num(tmpl, c->num, new_name, ncap)) return -1;
    size_t nl = strlen(new_name), el = strlen(ext);
    if (nl + el >= ncap) return -1;
    memcpy(new_name + nl, ext, el + 1);
    if (!*new_name || strlen(new_name) > FU_NAME || !strcmp(new_name, ".") ||
        !strcmp(new_name, "..") || strchr(new_name, '/')) return -1;
    return join_path(dir, new_name, full, cap);
}

static int cmp_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int cmp_dst(const void *a, const void *b) { return strcmp(((const plan *)a)->dst, ((const plan *)b)->dst); }

static void list_free(names *l) {
    for (size_t i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v); memset(l, 0, sizeof(*l));
}

static int list_dir(const char *dir, names *l) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e; int rc = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (l->n >= FU_MAX_ENTRIES) { rc = -2; break; }
        if (l->n == l->cap) {
            size_t cap = l->cap ? l->cap * 2 : 64;
            char **p = realloc(l->v, cap * sizeof(*p));
            if (!p) { rc = -1; break; }
            l->v = p; l->cap = cap;
        }
        if (!(l->v[l->n] = strdup(e->d_name))) { rc = -1; break; }
        l->n++;
    }
    closedir(d);
    if (l->n > 1) qsort(l->v, l->n, sizeof(*l->v), cmp_name);
    return rc;
}

static void add_change(ctx *c, const char *from, const char *to,
                       const char *status, const char *why) {
    if (c->changes >= FU_MAX_CHANGES) { c->trunc = 1; return; }
    if (c->changes) fu_json_add(c->j, ",");
    fu_json_add(c->j, "{\"from\":"); fu_json_str(c->j, from);
    fu_json_add(c->j, ",\"to\":"); fu_json_str(c->j, to ? to : "");
    fu_json_add(c->j, ",\"status\":"); fu_json_str(c->j, status);
    if (why) { fu_json_add(c->j, ",\"error\":"); fu_json_str(c->j, why); }
    fu_json_add(c->j, "}"); c->changes++;
}

static int make_temp(const char *dir, size_t idx, char *out, size_t cap) {
    char name[96];
    for (int k = 0; k < 128; k++) {
        int n = snprintf(name, sizeof(name), ".ejfu-%ld-%zu-%d.tmp", (long)getpid(), idx, k);
        if (n < 0 || (size_t)n >= sizeof(name) || join_path(dir, name, out, cap)) return -1;
        struct stat st;
        if (lstat(out, &st)) return errno == ENOENT ? 0 : -1;
    }
    return -1;
}

static void fail_batch(ctx *c, plan *p, size_t n, const char *why) {
    for (size_t i = 0; i < n; i++) {
        if (p[i].state < 0) continue;
        c->st->failed++;
        add_change(c, p[i].src, p[i].dst, "failed", why);
    }
}

static void apply(ctx *c, plan *p, size_t n, const char *dir) {
    size_t valid = 0;
    for (size_t i = 0; i < n; i++) if (!p[i].state) valid++;
    if (!valid) return;
    if (c->dry) {
        for (size_t i = 0; i < n; i++) if (!p[i].state) {
            c->st->renamed++;
            add_change(c, p[i].src, p[i].dst, "planned", NULL);
        }
        return;
    }
    int bad = 0;
    for (size_t i = 0; i < n && !bad; i++) {
        if (p[i].state) continue;
        p[i].tmp = malloc(FU_PATH);
        if (!p[i].tmp || make_temp(dir, i, p[i].tmp, FU_PATH) ||
            rename(p[i].src, p[i].tmp)) bad = 1;
        else p[i].state = 1;
    }
    if (bad) {
        for (size_t i = 0; i < n; i++)
            if (p[i].state == 1 && !rename(p[i].tmp, p[i].src)) p[i].state = 0;
        fail_batch(c, p, n, "batch rolled back");
        return;
    }
    for (size_t i = 0; i < n && !bad; i++) {
        if (p[i].state != 1) continue;
        if (rename(p[i].tmp, p[i].dst)) bad = 1;
        else p[i].state = 2;
    }
    if (bad) {
        for (size_t i = 0; i < n; i++) if (p[i].state == 2 && !rename(p[i].dst, p[i].tmp)) p[i].state = 1;
        for (size_t i = 0; i < n; i++) if (p[i].state == 1 && !rename(p[i].tmp, p[i].src)) p[i].state = 0;
        fail_batch(c, p, n, "batch rolled back");
        return;
    }
    for (size_t i = 0; i < n; i++) if (p[i].state == 2) {
        c->st->renamed++;
        add_change(c, p[i].src, p[i].dst, "renamed", NULL);
    }
}

static void process_dir(ctx *c, const char *dir, int depth) {
    names l; memset(&l, 0, sizeof(l));
    int lr = list_dir(dir, &l);
    if (lr == -1) { c->st->failed++; list_free(&l); return; }
    if (lr == -2) c->trunc = 1;
    plan *p = calloc(l.n ? l.n : 1, sizeof(*p));
    if (!p) { c->trunc = 1; list_free(&l); return; }

    size_t np = 0;
    for (size_t i = 0; i < l.n; i++) {
        c->st->scanned++;
        char full[FU_PATH], dst[FU_PATH], new_name[512];
        struct stat sb;
        if (join_path(dir, l.v[i], full, sizeof(full)) || lstat(full, &sb)) { c->st->failed++; continue; }
        if (!S_ISREG(sb.st_mode)) { c->st->skipped++; continue; }
        int bad = make_target(c, dir, l.v[i], dst, sizeof(dst), new_name, sizeof(new_name));
        c->num++;
        if (bad) { c->st->failed++; add_change(c, full, "", "failed", "invalid target name"); continue; }
        if (!strcmp(new_name, l.v[i])) { c->st->skipped++; continue; }
        c->st->matched++;
        p[np].src = strdup(full); p[np].dst = strdup(dst);
        if (!p[np].src || !p[np].dst) {
            free(p[np].src); free(p[np].dst); c->st->failed++; continue;
        }
        np++;
    }

    int conflict = 0;
    qsort(p, np, sizeof(*p), cmp_dst);
    for (size_t i = 0; i < np; i++) {
        struct stat sb;
        if (!lstat(p[i].dst, &sb) || (i && !strcmp(p[i - 1].dst, p[i].dst))) conflict = 1;
    }
    if (conflict) fail_batch(c, p, np, "target exists");
    else apply(c, p, np, dir);
    for (size_t i = 0; i < np; i++) { free(p[i].src); free(p[i].dst); free(p[i].tmp); }
    free(p);

    if (c->rec && depth < FU_MAX_DEPTH)
        for (size_t i = 0; i < l.n; i++) {
            char full[FU_PATH]; struct stat sb;
            if (!join_path(dir, l.v[i], full, sizeof(full)) && !lstat(full, &sb) && S_ISDIR(sb.st_mode))
                process_dir(c, full, depth + 1);
        }
    list_free(&l);
}

int batch_rename(const char *dir, const char *pattern, const char *replacement,
                 const char *prefix, const char *suffix, int start,
                 int dry_run, int recursive, fu_rename_stats *stats,
                 char **report_json) {
    if (!report_json) return -1;
    *report_json = NULL;
    struct stat sb;
    if (!dir || !*dir) { *report_json = NULL; return -1; }
    if (lstat(dir, &sb) || !S_ISDIR(sb.st_mode)) { *report_json = NULL; return -1; }
    fu_rename_stats local;
    if (!stats) stats = &local;
    memset(stats, 0, sizeof(*stats));

    fu_json j; fu_json_init(&j);
    fu_json_add(&j, "{\"status\":0,\"dir\":"); fu_json_str(&j, dir);
    fu_json_add(&j, ",\"dry_run\":"); fu_json_add(&j, dry_run ? "true" : "false");
    fu_json_add(&j, ",\"recursive\":"); fu_json_add(&j, recursive ? "true" : "false");
    fu_json_add(&j, ",\"changes\":[");
    ctx c; memset(&c, 0, sizeof(c));
    c.j = &j; c.st = stats; c.num = start; c.dry = dry_run; c.rec = recursive;
    c.pat = pattern ? pattern : ""; c.rep = replacement ? replacement : "";
    c.pre = prefix ? prefix : ""; c.suf = suffix ? suffix : "";
    process_dir(&c, dir, 0);

    fu_json_add(&j, "],\"scanned\":"); fu_json_num(&j, stats->scanned);
    fu_json_add(&j, ",\"matched\":"); fu_json_num(&j, stats->matched);
    fu_json_add(&j, ",\"renamed\":"); fu_json_num(&j, stats->renamed);
    fu_json_add(&j, ",\"skipped\":"); fu_json_num(&j, stats->skipped);
    fu_json_add(&j, ",\"failed\":"); fu_json_num(&j, stats->failed);
    fu_json_add(&j, ",\"truncated\":"); fu_json_add(&j, c.trunc ? "true" : "false");
    fu_json_add(&j, "}");
    *report_json = fu_json_take(&j);
    return *report_json ? 0 : -1;
}
