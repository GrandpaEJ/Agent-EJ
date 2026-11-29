/* Archive facade: content detection and one uniform view over ZIP, TAR and
 * GZIP.  ZIP keeps using the existing zero-copy zip_archive; TAR and GZIP are
 * read through read-only mappings owned by the context. */
#define _XOPEN_SOURCE 700
#include "archive.h"
#include "formats.h"

#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct archive_ctx {
    archive_kind kind;
    char *path;
    zip_archive *zip;
    tar_archive *tar;
    uint8_t *data;
    size_t size;
    int count;
    char *gz_name;
    size_t gz_size;
};

static int all_zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) if (p[i]) return 0;
    return 1;
}

static archive_kind detect_bytes(const uint8_t *d, size_t n) {
    if (n >= 3 && d[0] == 0x1f && d[1] == 0x8b && d[2] == 8) return ARCHIVE_GZIP;
    if (n >= 4 && d[0] == 'P' && d[1] == 'K' &&
        ((d[2] == 3 && d[3] == 4) || (d[2] == 5 && d[3] == 6) ||
         (d[2] == 7 && d[3] == 8))) return ARCHIVE_ZIP;
    if (n >= 512) {
        if (archive_tar_header_ok(d, 512)) return ARCHIVE_TAR;
        if (all_zero(d, 512) && n >= 1024 && all_zero(d + 512, 512))
            return ARCHIVE_TAR;                 /* empty tar (zero records) */
    }
    return ARCHIVE_UNKNOWN;
}

archive_kind archive_detect(const char *path) {
    uint8_t buf[1024];
    if (!path) return ARCHIVE_UNKNOWN;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return ARCHIVE_UNKNOWN;
    size_t got = 0;
    while (got < sizeof(buf)) {
        ssize_t r = read(fd, buf + got, sizeof(buf) - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    return detect_bytes(buf, got);
}

static char *gzip_entry_name(const char *path) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (!*base) base = "gzip";
    size_t n = strlen(base);
    char *s = malloc(n + 5);
    if (!s) return NULL;
    memcpy(s, base, n);
    memcpy(s + n, ".out", 5);
    return s;
}

archive_ctx *archive_open(const char *path) {
    if (!path) return NULL;
    archive_kind kind = archive_detect(path);
    if (kind == ARCHIVE_UNKNOWN) return NULL;
    archive_ctx *a = calloc(1, sizeof(*a));
    if (!a) return NULL;
    a->kind = kind;
    a->path = strdup(path);
    if (!a->path) { free(a); return NULL; }
    if (kind == ARCHIVE_ZIP) {
        a->zip = zip_open(path);
        if (!a->zip) goto fail;
        a->count = zip_get_num_entries(a->zip);
        if (a->count < 0) goto fail;
        return a;
    }
    if (archive_map_file(path, &a->data, &a->size) != 0 || a->size == 0) goto fail;
    if (kind == ARCHIVE_TAR) {
        a->tar = tar_open_mem(a->data, a->size);
        if (!a->tar) goto fail;
        a->count = tar_entry_count(a->tar);
        return a;
    }
    a->gz_size = gzip_stream_size(a->data, a->size, ARCHIVE_GZIP_MAX_OUT);
    if (a->gz_size == SIZE_MAX) goto fail;
    a->gz_name = gzip_entry_name(path);
    if (!a->gz_name) goto fail;
    a->count = 1;
    return a;
fail:
    archive_close(a);
    return NULL;
}

void archive_close(archive_ctx *a) {
    if (!a) return;
    if (a->tar) tar_close(a->tar);
    if (a->zip) zip_close(a->zip);
    archive_unmap_file(a->data, a->size);
    free(a->gz_name);
    free(a->path);
    free(a);
}

int archive_count(const archive_ctx *a) {
    return a ? a->count : 0;
}

const char *archive_entry_name(const archive_ctx *a, int i) {
    if (!a || i < 0 || i >= a->count) return NULL;
    if (a->kind == ARCHIVE_ZIP) return zip_get_entry_name(a->zip, i);
    if (a->kind == ARCHIVE_TAR) return tar_entry_name(a->tar, i);
    return a->gz_name;
}

size_t archive_entry_size(const archive_ctx *a, int i) {
    if (!a || i < 0 || i >= a->count) return 0;
    if (a->kind == ARCHIVE_ZIP) return zip_get_entry_size(a->zip, i);
    if (a->kind == ARCHIVE_TAR) return tar_entry_size(a->tar, i);
    return a->gz_size;
}

int archive_entry_is_dir(const archive_ctx *a, int i) {
    if (!a || i < 0 || i >= a->count) return 0;
    if (a->kind == ARCHIVE_ZIP) {
        const char *n = zip_get_entry_name(a->zip, i);
        size_t l = n ? strlen(n) : 0;
        return l && n[l - 1] == '/';
    }
    if (a->kind == ARCHIVE_TAR) return tar_entry_dir(a->tar, i);
    return 0;
}

void *archive_extract_entry(archive_ctx *a, int i, size_t *out_size) {
    if (!a || !out_size || i < 0 || i >= a->count) return NULL;
    *out_size = 0;
    if (a->kind == ARCHIVE_ZIP) return zip_extract_entry(a->zip, i, out_size);
    if (a->kind == ARCHIVE_TAR) return tar_entry_data(a->tar, i, out_size);
    return gzip_stream_decode(a->data, a->size, ARCHIVE_GZIP_MAX_OUT, out_size);
}

static void zip_extract_safe(archive_ctx *a, const char *out, int overwrite,
                             archive_extract_stats *st) {
    for (int i = 0; i < a->count; i++) {
        const char *name = archive_entry_name(a, i);
        if (!name || !*name) { st->skipped++; continue; }
        if (archive_entry_is_dir(a, i)) {
            int r = archive_fs_mkdir(out, name);
            if (r == -2) st->unsafe++;
            else if (r != 0) st->skipped++;
            else st->dirs++;
            continue;
        }
        size_t n = 0;
        void *data = archive_extract_entry(a, i, &n);
        if (!data) { st->skipped++; continue; }
        int r = archive_fs_write(out, name, data, n, overwrite);
        free(data);
        if (r == -2) st->unsafe++;
        else if (r != 0) st->skipped++;
        else { st->files++; st->bytes += n; }
    }
}

int archive_extract_all_stats(archive_ctx *a, const char *out_dir, int overwrite,
                              archive_extract_stats *st) {
    if (!a || !out_dir) return -1;
    archive_extract_stats local;
    if (!st) st = &local;
    memset(st, 0, sizeof(*st));
    if (archive_mkdirs(out_dir, 0700) != 0) return -1;
    if (a->kind == ARCHIVE_ZIP) {
        zip_extract_safe(a, out_dir, overwrite, st);
        return 0;
    }
    if (a->kind == ARCHIVE_TAR)
        return tar_extract_all(a->tar, out_dir, overwrite, st);
    size_t n = 0;
    void *data = gzip_stream_decode(a->data, a->size, ARCHIVE_GZIP_MAX_OUT, &n);
    if (!data) { st->skipped++; return -1; }
    int r = archive_fs_write(out_dir, a->gz_name, data, n, overwrite);
    free(data);
    if (r == -2) st->unsafe++;
    else if (r != 0) st->skipped++;
    else { st->files++; st->bytes += n; }
    return 0;
}

int archive_extract_all(archive_ctx *a, const char *out_dir) {
    return archive_extract_all_stats(a, out_dir, 0, NULL);
}
