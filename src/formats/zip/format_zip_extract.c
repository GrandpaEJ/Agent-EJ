#include "format_zip_internal.h"
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Per-entry ceiling for extraction, independent of an attacker-controlled
 * header size. Matches the inflater's default cap. */
#define ZIP_EXTRACT_MAX_ENTRY ((size_t)256 << 20)

static int make_dirs(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = '\0'; mkdir(tmp, 0755); *p = '/'; }
    }
    return mkdir(tmp, 0755);
}

void *zip_extract_entry(zip_archive *za, int index, size_t *out_size) {
    if (!za || !out_size || index < 0 || index >= za->num_entries) return NULL;
    *out_size = 0;
    struct zip_entry *e = &za->entries[index];

    /* Validate the local header against the central-directory entry before
     * trusting any size or offset. All arithmetic is size_t based. */
    size_t lh = e->lh_offset;
    if (lh > za->size || sizeof(lfh_t) > za->size - lh) return NULL;
    const lfh_t *lfh = (const lfh_t *)(za->data + lh);
    if (lfh->sig != LFH_SIG || lfh->method != e->method) return NULL;
    if (lfh->flags & 1) return NULL;              /* encrypted */
    if (e->comp_size == 0xffffffffu || e->uncomp_size == 0xffffffffu ||
        lfh->comp_size == 0xffffffffu || lfh->uncomp_size == 0xffffffffu)
        return NULL;                              /* ZIP64 unsupported */

    size_t hdr = sizeof(lfh_t);
    if ((size_t)lfh->name_len > za->size - lh - hdr) return NULL;
    size_t data_off = lh + hdr + lfh->name_len;
    if ((size_t)lfh->extra_len > za->size - data_off) return NULL;
    data_off += lfh->extra_len;

    if (lfh->name_len != e->name_len || !e->name ||
        memcmp(za->data + lh + hdr, e->name, e->name_len) != 0) return NULL;
    if (!(lfh->flags & 8)) {                       /* no data descriptor */
        if (lfh->comp_size != e->comp_size ||
            lfh->uncomp_size != e->uncomp_size) return NULL;
    } else if (e->comp_size == 0 && e->uncomp_size == 0) {
        return NULL;                              /* sizes not recoverable */
    }
    if ((size_t)e->comp_size > za->size - data_off) return NULL;
    if (e->uncomp_size > ZIP_EXTRACT_MAX_ENTRY) return NULL;
    uint8_t *comp_data = za->data + data_off;

    if (e->method == 0) {
        if (e->comp_size != e->uncomp_size) return NULL;
        void *out = malloc(e->uncomp_size > 0 ? e->uncomp_size : 1);
        if (!out) return NULL;
        if (e->uncomp_size > 0) memcpy(out, comp_data, e->uncomp_size);
        *out_size = e->uncomp_size;
        return out;
    } else if (e->method == 8) {
        if (e->uncomp_size == 0 && e->comp_size == 0) {
            void *out = malloc(1);
            if (out) *out_size = 0;
            return out;
        }
        size_t got = 0;
        void *out = zip_inflate_capped(comp_data, e->comp_size,
                                       e->uncomp_size, &got);
        if (!out || got != e->uncomp_size) {
            free(out);
            return NULL;
        }
        *out_size = got;
        return out;
    }
    return NULL;
}

int zip_extract_all(zip_archive *za, const char *out_dir) {
    if (!za || !out_dir) return -1;
    make_dirs(out_dir);

    for (int i = 0; i < za->num_entries; i++) {
        const char *name = zip_get_entry_name(za, i);
        if (!name) continue;

        char full[1024];
        snprintf(full, sizeof(full), "%s/%s", out_dir, name);
        size_t nlen = strlen(name);
        if (nlen > 0 && name[nlen - 1] == '/') {
            mkdir(full, 0755);
            continue;
        }

        char dir[1024];
        snprintf(dir, sizeof(dir), "%s", full);
        char *slash = strrchr(dir, '/');
        if (slash) { *slash = '\0'; make_dirs(dir); }

        size_t sz;
        void *data = zip_extract_entry(za, i, &sz);
        if (!data) continue;
        FILE *fp = fopen(full, "wb");
        if (fp) { fwrite(data, 1, sz, fp); fclose(fp); }
        free(data);
    }
    return 0;
}
