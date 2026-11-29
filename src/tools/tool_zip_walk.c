#define _XOPEN_SOURCE 700
#include "tool_zip_internal.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int not_dot(const struct dirent *d) {
    return strcmp(d->d_name, ".") != 0 && strcmp(d->d_name, "..") != 0;
}

static int name_order(const struct dirent **a, const struct dirent **b) {
    return strcmp((*a)->d_name, (*b)->d_name);
}

static int add_dir(zip_writer *zw, const char *root, const char *rel,
                   int compress, int align, zip_add_stats *st, int depth) {
    if (depth > 64) return -1;
    char full[4096];
    int n = rel[0] ? snprintf(full, sizeof(full), "%s/%s", root, rel)
                   : snprintf(full, sizeof(full), "%s", root);
    if (n < 0 || (size_t)n >= sizeof(full)) return -1;
    struct dirent **list = NULL;
    int cnt = scandir(full, &list, not_dot, name_order), rc = 0;
    if (cnt < 0) return -1;
    for (int i = 0; i < cnt; i++) {
        char child[4096], cfull[4096];
        int a = rel[0] ? snprintf(child, sizeof(child), "%s/%s", rel, list[i]->d_name)
                       : snprintf(child, sizeof(child), "%s", list[i]->d_name);
        int b = snprintf(cfull, sizeof(cfull), "%s/%s", full, list[i]->d_name);
        if (a < 0 || (size_t)a >= sizeof(child) || b < 0 || (size_t)b >= sizeof(cfull)) { rc = -1; break; }
        struct stat s;
        if (lstat(cfull, &s) != 0) continue;
        if (S_ISDIR(s.st_mode)) { rc = add_dir(zw, root, child, compress, align, st, depth + 1); if (rc) break; continue; }
        if (!S_ISREG(s.st_mode)) continue;
        if (s.st_size < 0 || (uint64_t)s.st_size > ZIP_MAX_UNCOMPRESSED) { st->skipped++; continue; }
        size_t sz = (size_t)s.st_size;
        FILE *f = fopen(cfull, "rb");
        uint8_t *buf = f ? malloc(sz ? sz : 1) : NULL;
        if (!f || !buf) { if (f) fclose(f); free(buf); rc = -1; break; }
        size_t got = fread(buf, 1, sz, f);
        if (got != sz || ferror(f)) { free(buf); fclose(f); rc = -1; break; }
        fclose(f);
        rc = zip_writer_add(zw, child, buf, sz, compress, align) == 0 ? 0 : -1;
        free(buf);
        if (rc) break;
        st->added++; st->bytes += sz;
    }
    for (int i = 0; i < cnt; i++) free(list[i]);
    free(list);
    return rc;
}

int zip_add_tree(zip_writer *zw, const char *root, int compress, int align, zip_add_stats *st) {
    memset(st, 0, sizeof(*st));
    return add_dir(zw, root, "", compress, align, st, 0);
}
