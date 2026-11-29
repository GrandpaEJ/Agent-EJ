/* TAR entry storage, accessors and safe extraction.  The parser in
 * format_tar.c only sees tar_archive through these helpers. */
#include "archive.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    char *name;
    char *link;
    size_t size;
    size_t off;
    unsigned char type;                 /* '0', '5', '2' or '1' */
    int dir;
} tar_entry;

struct tar_archive {
    const uint8_t *data;
    size_t size;
    tar_entry *entries;
    int count;
    int cap;
};

tar_archive *tar_new(const uint8_t *data, size_t size) {
    tar_archive *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->data = data;
    t->size = size;
    return t;
}

static int tar_grow(tar_archive *t) {
    if (t->count < t->cap) return 0;
    int cap = t->cap ? t->cap * 2 : 16;
    if (cap < t->cap || (size_t)cap > SIZE_MAX / sizeof(*t->entries)) return -1;
    tar_entry *e = realloc(t->entries, (size_t)cap * sizeof(*e));
    if (!e) return -1;
    t->entries = e;
    t->cap = cap;
    return 0;
}

int tar_add_entry(tar_archive *t, const char *name, const char *link,
                  size_t size, size_t off, unsigned char type, int dir) {
    if (tar_grow(t) != 0) return -1;
    char *nm = strdup(name);
    char *ln = (type == '2' || type == '1') ? strdup(link ? link : "") : NULL;
    if (!nm || ((type == '2' || type == '1') && !ln)) {
        free(nm);
        free(ln);
        return -1;
    }
    tar_entry *e = &t->entries[t->count++];
    e->name = nm;
    e->link = ln;
    e->size = dir ? 0 : size;
    e->off = off;
    e->type = type;
    e->dir = dir;
    return 0;
}

void tar_close(tar_archive *t) {
    if (!t) return;
    for (int i = 0; i < t->count; i++) {
        free(t->entries[i].name);
        free(t->entries[i].link);
    }
    free(t->entries);
    free(t);
}

int tar_entry_count(const tar_archive *t) {
    return t ? t->count : 0;
}

const char *tar_entry_name(const tar_archive *t, int i) {
    return (t && i >= 0 && i < t->count) ? t->entries[i].name : NULL;
}

size_t tar_entry_size(const tar_archive *t, int i) {
    return (t && i >= 0 && i < t->count) ? t->entries[i].size : 0;
}

int tar_entry_dir(const tar_archive *t, int i) {
    return (t && i >= 0 && i < t->count) ? t->entries[i].dir : 0;
}

void *tar_entry_data(const tar_archive *t, int i, size_t *out_size) {
    if (!out_size || !t || i < 0 || i >= t->count) return NULL;
    *out_size = 0;
    const tar_entry *e = &t->entries[i];
    if (e->dir) return malloc(1);
    if (e->type == '2' || e->type == '1') {
        size_t n = e->link ? strlen(e->link) : 0;
        char *p = malloc(n + 1);
        if (!p) return NULL;
        if (n) memcpy(p, e->link, n);
        p[n] = '\0';
        *out_size = n;
        return p;
    }
    if (e->type != '0' && e->type != '7') return NULL;
    if (e->size > ARCHIVE_MAX_ENTRY) return NULL;
    if (e->off > t->size || e->size > t->size - e->off) return NULL;
    uint8_t *p = malloc(e->size ? e->size : 1);
    if (!p) return NULL;
    if (e->size) memcpy(p, t->data + e->off, e->size);
    *out_size = e->size;
    return p;
}

int tar_extract_all(const tar_archive *t, const char *out_dir, int overwrite,
                    archive_extract_stats *st) {
    if (!t || !out_dir) return -1;
    if (st) memset(st, 0, sizeof(*st));
    for (int i = 0; i < t->count; i++) {
        const tar_entry *e = &t->entries[i];
        int r;
        if (e->dir) {
            r = archive_fs_mkdir(out_dir, e->name);
            if (r == 0) { if (st) st->dirs++; }
            else if (r == -2) { if (st) st->unsafe++; }
            else if (st) st->skipped++;
            continue;
        }
        if (e->type == '2') {
            r = archive_fs_symlink(out_dir, e->name, e->link, overwrite);
            if (r == 0) { if (st) st->files++; }
            else if (r == -2) { if (st) st->unsafe++; }
            else if (st) st->skipped++;
            continue;
        }
        if (e->type == '0' || e->type == '7') {
            if (e->size > ARCHIVE_MAX_ENTRY) { if (st) st->skipped++; continue; }
            if (e->off > t->size || e->size > t->size - e->off) {
                if (st) st->skipped++;
                continue;
            }
            r = archive_fs_write(out_dir, e->name, t->data + e->off, e->size,
                                 overwrite);
            if (r == 0) { if (st) { st->files++; st->bytes += e->size; } }
            else if (r == -2) { if (st) st->unsafe++; }
            else if (st) st->skipped++;
            continue;
        }
        if (st) st->skipped++;         /* hard links and device nodes */
    }
    return 0;
}
