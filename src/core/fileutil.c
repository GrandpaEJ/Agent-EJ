/*
 * fileutil.c — apparent-size directory accounting and streaming split/join.
 *
 * Disk usage records one entry per reported directory, sums regular files
 * bottom-up and never follows symlinks.  Split/join use O_EXCL outputs and
 * 64 KiB buffers; split removes partially written parts if anything fails.
 */
#include "fileutil.h"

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
#define FU_BLOCK (64u * 1024u)
#define FU_DU_DEPTH 64
#define FU_DU_MAX 200000u
#define FU_MAX_PARTS 100000u

typedef struct { char *path; uint64_t bytes, files; int depth; } du_ent;
typedef struct {
    du_ent *v;
    size_t n, cap, max;
    int report_depth, truncated;
    uint64_t errors;
} du_ctx;

static int join_path(const char *dir, const char *name, char *out, size_t cap) {
    size_t n = strlen(dir);
    int r = snprintf(out, cap, "%s%s%s", dir, (n && dir[n - 1] == '/') ? "" : "/", name);
    return (r > 0 && (size_t)r < cap) ? 0 : -1;
}

static char *error_json(const char *msg) {
    fu_json j;
    fu_json_init(&j);
    fu_json_add(&j, "{\"status\":1,\"error\":"); fu_json_str(&j, msg);
    fu_json_add(&j, "}");
    return fu_json_take(&j);
}

static void jkv(fu_json *j, const char *key, uint64_t v) {
    fu_json_add(j, ",\""); fu_json_add(j, key); fu_json_add(j, "\":"); fu_json_num(j, v);
}

static int du_add(du_ctx *c, const char *path, int depth) {
    if (c->n >= c->max) { c->truncated = 1; return -1; }
    if (c->n == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 64;
        du_ent *p = realloc(c->v, cap * sizeof(*p));
        if (!p) return -1;
        c->v = p; c->cap = cap;
    }
    if (!(c->v[c->n].path = strdup(path))) return -1;
    c->v[c->n].bytes = c->v[c->n].files = 0;
    c->v[c->n].depth = depth;
    c->n++;
    return 0;
}

static int du_scan(du_ctx *c, const char *path, int depth,
                   uint64_t *out_bytes, uint64_t *out_files) {
    struct stat sb;
    if (lstat(path, &sb) || !S_ISDIR(sb.st_mode)) { c->errors++; return -1; }
    if (c->n >= c->max) { c->truncated = 1; return -1; }
    size_t self = SIZE_MAX;
    if (depth <= c->report_depth) {
        if (du_add(c, path, depth)) return -1;
        self = c->n - 1;
    }
    uint64_t bytes = 0, files = 0;
    DIR *d = opendir(path);
    if (!d) c->errors++;
    else {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char child[FU_PATH];
            struct stat cs;
            if (join_path(path, de->d_name, child, sizeof(child)) ||
                lstat(child, &cs)) { c->errors++; continue; }
            if (S_ISREG(cs.st_mode)) {
                if (cs.st_size > 0) bytes += (uint64_t)cs.st_size;
                files++;
            } else if (S_ISDIR(cs.st_mode) && depth < FU_DU_DEPTH) {
                uint64_t cb = 0, cf = 0;
                if (!du_scan(c, child, depth + 1, &cb, &cf)) {
                    bytes += cb; files += cf;
                }
            }
            if (c->truncated) break;
        }
        closedir(d);
    }
    if (self != SIZE_MAX) { c->v[self].bytes = bytes; c->v[self].files = files; }
    *out_bytes = bytes; *out_files = files;
    return 0;
}

static int cmp_du(const void *pa, const void *pb) {
    const du_ent *a = pa, *b = pb;
    if (a->bytes != b->bytes) return a->bytes > b->bytes ? -1 : 1;
    return strcmp(a->path, b->path);
}

int disk_usage(const char *root, int depth, int limit, char **json) {
    if (!json) return -1;
    *json = NULL;
    struct stat sb;
    if (!root || !*root) { *json = error_json("missing root"); return -1; }
    if (lstat(root, &sb) || !S_ISDIR(sb.st_mode)) {
        *json = error_json("not a directory"); return -1;
    }
    depth = depth < 0 ? 0 : (depth > FU_DU_DEPTH ? FU_DU_DEPTH : depth);
    limit = limit < 1 ? 10 : (limit > 1000 ? 1000 : limit);
    du_ctx c;
    memset(&c, 0, sizeof(c));
    c.max = FU_DU_MAX; c.report_depth = depth;
    uint64_t bytes = 0, files = 0;
    if (du_scan(&c, root, 0, &bytes, &files)) {
        for (size_t i = 0; i < c.n; i++) free(c.v[i].path);
        free(c.v);
        *json = error_json("cannot scan directory");
        return -1;
    }
    qsort(c.v, c.n, sizeof(*c.v), cmp_du);
    fu_json j;
    fu_json_init(&j);
    fu_json_add(&j, "{\"status\":0,\"root\":"); fu_json_str(&j, root);
    jkv(&j, "depth", (uint64_t)depth);
    jkv(&j, "total_bytes", bytes);
    jkv(&j, "total_files", files);
    jkv(&j, "dirs", (uint64_t)c.n);
    jkv(&j, "errors", c.errors);
    fu_json_add(&j, ",\"truncated\":"); fu_json_add(&j, c.truncated ? "true" : "false");
    fu_json_add(&j, ",\"top\":[");
    size_t top = c.n < (size_t)limit ? c.n : (size_t)limit;
    for (size_t i = 0; i < top; i++) {
        if (i) fu_json_add(&j, ",");
        fu_json_add(&j, "{\"path\":"); fu_json_str(&j, c.v[i].path);
        jkv(&j, "bytes", c.v[i].bytes);
        jkv(&j, "files", c.v[i].files);
        jkv(&j, "depth", (uint64_t)c.v[i].depth);
        fu_json_add(&j, "}");
    }
    fu_json_add(&j, "]}");
    for (size_t i = 0; i < c.n; i++) free(c.v[i].path);
    free(c.v);
    *json = fu_json_take(&j);
    return *json ? 0 : -1;
}

/* ------------------------------------------------------------------ split/join */
static void err_set(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s", msg ? msg : "");
}

static int err_errno(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s: %s", msg, strerror(errno));
    return -1;
}

static int part_name(const char *prefix, unsigned idx, char *out, size_t cap) {
    int n = snprintf(out, cap, "%s.part%03u", prefix, idx);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static FILE *create_excl(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, "wb");
    if (!f) { close(fd); unlink(path); }
    return f;
}

int split_file(const char *path, const char *out_prefix, uint64_t chunk_size,
               unsigned *parts, uint64_t *bytes, char *err, size_t errcap) {
    if (parts) *parts = 0;
    if (bytes) *bytes = 0;
    err_set(err, errcap, "");
    /* O_EXCL everywhere: a failed run removes only parts it just created. */
    if (!path || !*path || !out_prefix || !*out_prefix || !chunk_size) {
        err_set(err, errcap, "invalid argument"); return -1;
    }
    struct stat sb;
    if (lstat(path, &sb) || !S_ISREG(sb.st_mode) || sb.st_size < 0) {
        err_errno(err, errcap, "not a regular file"); return -1;
    }
    FILE *in = fopen(path, "rb");
    if (!in) return err_errno(err, errcap, "cannot open input");
    uint8_t *buf = malloc(FU_BLOCK);
    if (!buf) { fclose(in); err_set(err, errcap, "out of memory"); return -1; }

    uint64_t total = (uint64_t)sb.st_size, off = 0;
    unsigned made = 0; int rc = 0;

    while (rc == 0 && (off < total || made == 0)) {
        char pname[FU_PATH];
        if (part_name(out_prefix, made + 1, pname, sizeof(pname))) {
            err_set(err, errcap, "part path too long"); rc = -1; break;
        }
        FILE *out = create_excl(pname);
        if (!out) { err_errno(err, errcap, "cannot create part"); rc = -1; break; }
        uint64_t want = total - off;
        if (want > chunk_size) want = chunk_size;
        uint64_t got = 0;
        while (got < want) {
            size_t ask = want - got > FU_BLOCK ? FU_BLOCK : (size_t)(want - got);
            size_t n = fread(buf, 1, ask, in);
            if (!n) break;
            if (fwrite(buf, 1, n, out) != n) {
                fclose(out); err_errno(err, errcap, "write failed"); rc = -1; break;
            }
            got += n;
        }
        if (rc == 0 && fclose(out)) { err_errno(err, errcap, "close failed"); rc = -1; }
        if (rc) { unlink(pname); break; }
        made++; off += got;
        if (ferror(in)) { err_errno(err, errcap, "read failed"); rc = -1; break; }
        if (got < want) total = off;
    }
    fclose(in); free(buf);
    if (rc) {
        for (unsigned i = 1; i <= made; i++) {
            char pname[FU_PATH];
            if (!part_name(out_prefix, i, pname, sizeof(pname))) unlink(pname);
        }
        return -1;
    }
    if (parts) *parts = made;
    if (bytes) *bytes = off;
    return 0;
}


int join_file(const char *prefix, const char *out, unsigned parts,
              uint64_t *bytes, char *err, size_t errcap) {
    if (bytes) *bytes = 0;
    err_set(err, errcap, "");
    if (!prefix || !*prefix || !out || !*out || !parts || parts > FU_MAX_PARTS) {
        err_set(err, errcap, "invalid argument"); return -1;
    }
    FILE *dst = create_excl(out);
    if (!dst) return err_errno(err, errcap, "cannot create output");
    uint8_t *buf = malloc(FU_BLOCK);
    if (!buf) { fclose(dst); unlink(out); err_set(err, errcap, "out of memory"); return -1; }

    uint64_t total = 0; int rc = 0;
    for (unsigned i = 1; i <= parts && !rc; i++) {
        char pname[FU_PATH];
        struct stat sb;
        if (part_name(prefix, i, pname, sizeof(pname)) ||
            lstat(pname, &sb) || !S_ISREG(sb.st_mode)) {
            err_set(err, errcap, "missing or invalid part"); rc = -1; break;
        }
        FILE *src = fopen(pname, "rb");
        if (!src) { err_errno(err, errcap, "cannot open part"); rc = -1; break; }
        size_t n;
        while ((n = fread(buf, 1, FU_BLOCK, src))) {
            if (fwrite(buf, 1, n, dst) != n) {
                err_errno(err, errcap, "write failed"); rc = -1; break;
            }
            total += n;
        }
        if (!rc && ferror(src)) { err_errno(err, errcap, "read failed"); rc = -1; }
        fclose(src);
    }
    if (fclose(dst) && !rc) { err_errno(err, errcap, "close failed"); rc = -1; }
    free(buf);
    if (rc) { unlink(out); return -1; }
    if (bytes) *bytes = total;
    return 0;
}
