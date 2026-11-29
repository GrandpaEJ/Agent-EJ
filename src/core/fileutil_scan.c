/*
 * fileutil_scan.c — duplicate discovery and recursive permission changes.
 *
 * Duplicates are grouped by size before any hashing, so only same-size files
 * are read.  Hard links are collapsed by (st_dev, st_ino), symlinks are
 * ignored and the candidate array is capped.  Permission walks use lstat and
 * lchown so symlinks are never followed.
 */
#include "fileutil.h"
#include "crypto.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define FU_PATH 4096
#define FU_DEPTH 64
#define FU_DUP_DEFAULT 10000u
#define FU_DUP_HARD 200000u

typedef struct {
    char *path; uint64_t size; dev_t dev; ino_t ino; uint8_t digest[32]; int hashed;
} dup_ent;
typedef struct {
    dup_ent *v; size_t n, cap; uint64_t max, min, scanned, hardlinks; int truncated;
} dup_ctx;

static int join_path(const char *dir, const char *name, char *out, size_t cap) {
    size_t n = strlen(dir);
    int r = snprintf(out, cap, "%s%s%s", dir, (n && dir[n - 1] == '/') ? "" : "/", name);
    return (r > 0 && (size_t)r < cap) ? 0 : -1;
}

static int cmp_devino(const void *pa, const void *pb) {
    const dup_ent *a = pa, *b = pb;
    if (a->dev != b->dev) return a->dev < b->dev ? -1 : 1;
    if (a->ino != b->ino) return a->ino < b->ino ? -1 : 1;
    return strcmp(a->path, b->path);
}

static int cmp_size(const void *pa, const void *pb) {
    const dup_ent *a = pa, *b = pb;
    if (a->size != b->size) return a->size < b->size ? -1 : 1;
    return strcmp(a->path, b->path);
}

static int cmp_digest(const void *pa, const void *pb) {
    const dup_ent *a = pa, *b = pb;
    if (a->hashed != b->hashed) return a->hashed ? -1 : 1;
    if (a->hashed) {
        int c = memcmp(a->digest, b->digest, 32);
        if (c) return c;
    }
    return strcmp(a->path, b->path);
}

static int dup_add(dup_ctx *c, const char *path, uint64_t size, dev_t dev, ino_t ino) {
    if (c->n >= c->max) { c->truncated = 1; return -1; }
    if (c->n == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 128;
        dup_ent *p = realloc(c->v, cap * sizeof(*p));
        if (!p) return -1;
        c->v = p; c->cap = cap;
    }
    if (!(c->v[c->n].path = strdup(path))) return -1;
    c->v[c->n].size = size; c->v[c->n].dev = dev; c->v[c->n].ino = ino;
    c->v[c->n].hashed = 0; c->n++;
    return 0;
}

static int dup_collect(dup_ctx *c, const char *dir, int depth) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char path[FU_PATH]; struct stat sb;
        if (join_path(dir, de->d_name, path, sizeof(path)) || lstat(path, &sb)) continue;
        c->scanned++;
        if (S_ISREG(sb.st_mode)) {
            if (sb.st_size >= 0 && (uint64_t)sb.st_size >= c->min &&
                dup_add(c, path, (uint64_t)sb.st_size, sb.st_dev, sb.st_ino)) {
                if (c->truncated) break;
                closedir(d); return -1;
            }
        } else if (S_ISDIR(sb.st_mode) && depth < FU_DEPTH) {
            if (dup_collect(c, path, depth + 1) && !c->truncated) {
                closedir(d); return -1;
            }
            if (c->truncated) break;
        }
    }
    closedir(d);
    return 0;
}

static int sha256_file(const char *path, uint8_t out[32]) {
    struct stat sb;
    if (lstat(path, &sb) || !S_ISREG(sb.st_mode)) return -1;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;
    FILE *fp = fdopen(fd, "rb");
    if (!fp) { close(fd); return -1; }
    uint8_t *buf = malloc(64u * 1024u);
    if (!buf) { fclose(fp); return -1; }
    sha256_ctx ctx; sha256_init(&ctx);
    size_t n; int bad = 0;
    while ((n = fread(buf, 1, 64u * 1024u, fp))) sha256_update(&ctx, buf, n);
    if (ferror(fp)) bad = 1;
    fclose(fp); free(buf);
    if (bad) return -1;
    sha256_final(&ctx, out);
    return 0;
}

static char *scan_error(const char *msg) {
    fu_json j; fu_json_init(&j);
    fu_json_add(&j, "{\"status\":1,\"error\":"); fu_json_str(&j, msg);
    fu_json_add(&j, "}");
    return fu_json_take(&j);
}

static void emit_group(fu_json *j, dup_ent *v, size_t n, uint64_t *groups,
                       uint64_t *files, uint64_t *wasted, int *first) {
    uint64_t w = (uint64_t)(n - 1) * v[0].size;
    *groups += 1; *files += (uint64_t)n; *wasted += w;
    if (!*first) fu_json_add(j, ",");
    *first = 0;
    fu_json_add(j, "{\"size\":"); fu_json_num(j, v[0].size);
    fu_json_add(j, ",\"count\":"); fu_json_num(j, (uint64_t)n);
    fu_json_add(j, ",\"wasted\":"); fu_json_num(j, w);
    fu_json_add(j, ",\"files\":[");
    for (size_t i = 0; i < n; i++) { if (i) fu_json_add(j, ","); fu_json_str(j, v[i].path); }
    fu_json_add(j, "]}");
}

static void dup_free(dup_ctx *c) {
    for (size_t i = 0; i < c->n; i++) free(c->v[i].path);
    free(c->v); memset(c, 0, sizeof(*c));
}

int find_duplicates(const char *root, uint64_t min_size, size_t max_files, char **json) {
    if (!json) return -1;
    *json = NULL;
    struct stat sb;
    if (!root || !*root) { *json = scan_error("missing root"); return -1; }
    if (lstat(root, &sb) || !S_ISDIR(sb.st_mode)) {
        *json = scan_error("not a directory"); return -1;
    }
    dup_ctx c; memset(&c, 0, sizeof(c));
    c.min = min_size;
    c.max = max_files ? (uint64_t)max_files : FU_DUP_DEFAULT;
    if (c.max > FU_DUP_HARD) c.max = FU_DUP_HARD;
    if (dup_collect(&c, root, 0)) { dup_free(&c); *json = scan_error("out of memory"); return -1; }

    if (c.n > 1) qsort(c.v, c.n, sizeof(*c.v), cmp_devino);
    size_t w = 0;
    for (size_t i = 0; i < c.n; i++) {
        if (w && c.v[i].dev == c.v[w - 1].dev && c.v[i].ino == c.v[w - 1].ino) {
            free(c.v[i].path); c.hardlinks++;
        } else { if (w != i) c.v[w] = c.v[i]; w++; }
    }
    c.n = w;
    if (c.n > 1) qsort(c.v, c.n, sizeof(*c.v), cmp_size);

    fu_json j; fu_json_init(&j);
    fu_json_add(&j, "{\"status\":0,\"root\":"); fu_json_str(&j, root);
    fu_json_add(&j, ",\"min_size\":"); fu_json_num(&j, min_size);
    fu_json_add(&j, ",\"scanned\":"); fu_json_num(&j, c.scanned);
    fu_json_add(&j, ",\"candidates\":"); fu_json_num(&j, (uint64_t)c.n);
    fu_json_add(&j, ",\"hardlinks_skipped\":"); fu_json_num(&j, c.hardlinks);
    fu_json_add(&j, ",\"duplicates\":[");

    uint64_t groups = 0, dup_files = 0, wasted = 0, hash_errors = 0;
    int first = 1;
    for (size_t i = 0; i < c.n; ) {
        size_t k = i + 1;
        while (k < c.n && c.v[k].size == c.v[i].size) k++;
        if (k - i >= 2) {
            for (size_t h = i; h < k; h++) c.v[h].hashed = sha256_file(c.v[h].path, c.v[h].digest) == 0;
            qsort(c.v + i, k - i, sizeof(*c.v), cmp_digest);
            size_t a = i;
            while (a < k) {
                if (!c.v[a].hashed) { hash_errors += (uint64_t)(k - a); break; }
                size_t b = a + 1;
                while (b < k && c.v[b].hashed && !memcmp(c.v[a].digest, c.v[b].digest, 32)) b++;
                if (b - a >= 2) emit_group(&j, c.v + a, b - a, &groups, &dup_files, &wasted, &first);
                a = b;
            }
        }
        i = k;
    }
    fu_json_add(&j, "],\"groups\":"); fu_json_num(&j, groups);
    fu_json_add(&j, ",\"duplicate_files\":"); fu_json_num(&j, dup_files);
    fu_json_add(&j, ",\"wasted_bytes\":"); fu_json_num(&j, wasted);
    fu_json_add(&j, ",\"hash_errors\":"); fu_json_num(&j, hash_errors);
    fu_json_add(&j, ",\"truncated\":"); fu_json_add(&j, c.truncated ? "true" : "false");
    fu_json_add(&j, "}");
    dup_free(&c);
    *json = fu_json_take(&j);
    return *json ? 0 : -1;
}

/* --------------------------------------------------------------- permissions */
static void perm_walk(const char *path, unsigned mode, long uid, long gid,
                      int chown, int recursive, int depth, fu_perm_stats *st) {
    struct stat sb;
    if (lstat(path, &sb)) { st->failed++; return; }
    if (!chown && S_ISLNK(sb.st_mode)) st->skipped++;
    else if ((chown ? lchown(path, (uid_t)uid, (gid_t)gid) : chmod(path, (mode_t)mode)) == 0)
        st->changed++;
    else st->failed++;
    if (!recursive || !S_ISDIR(sb.st_mode) || depth >= FU_DEPTH) return;
    DIR *d = opendir(path);
    if (!d) { st->failed++; return; }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[FU_PATH];
        if (!join_path(path, de->d_name, child, sizeof(child)))
            perm_walk(child, mode, uid, gid, chown, recursive, depth + 1, st);
    }
    closedir(d);
}

int chmod_path(const char *path, unsigned mode, int recursive, fu_perm_stats *stats) {
    fu_perm_stats local;
    if (!stats) stats = &local;
    memset(stats, 0, sizeof(*stats));
    struct stat sb;
    if (!path || !*path || lstat(path, &sb)) { stats->failed++; return -1; }
    perm_walk(path, mode & 07777u, -1, -1, 0, recursive, 0, stats);
    return 0;
}

int chown_path(const char *path, long uid, long gid, int recursive, fu_perm_stats *stats) {
    fu_perm_stats local;
    if (!stats) stats = &local;
    memset(stats, 0, sizeof(*stats));
    struct stat sb;
    if (!path || !*path || uid < -1 || gid < -1 || lstat(path, &sb)) {
        stats->failed++; return -1;
    }
    perm_walk(path, 0, uid, gid, 1, recursive, 0, stats);
    return 0;
}
