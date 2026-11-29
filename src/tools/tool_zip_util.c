#define _XOPEN_SOURCE 700
#include "tool_zip_internal.h"
#include "../formats/zip/format_zip_internal.h"
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int zip_meta_scan(zip_archive *za, zip_meta_t *m) {
    memset(m, 0, sizeof(*m));
    if (!za || !za->data || za->size < 22) return -1;
    size_t off = za->size - 22, low = za->size > 65557 ? za->size - 65557 : 0;
    while (rd32(za->data + off) != EOCD_SIG) { if (off == low) return -1; off--; }
    const eocd_t *e = (const eocd_t *)(za->data + off);
    m->eocd_offset = off; m->cd_offset = e->cd_offset; m->cd_size = e->cd_size;
    m->zip64 = e->num_on_disk == 0xffff || e->num_total == 0xffff ||
               e->cd_size == 0xffffffffu || e->cd_offset == 0xffffffffu;
    if ((size_t)e->comment_len <= za->size - off - 22) {
        m->comment = (const char *)(za->data + off + 22); m->comment_len = e->comment_len;
    }
    int n = zip_get_num_entries(za);
    if (!m->zip64) {
        if ((size_t)e->cd_offset > za->size || e->cd_size > za->size - e->cd_offset) return -1;
        zip_cd_iter it; zip_cd_iter_init(&it, za, e->cd_offset);
        for (int i = 0; i < n; i++) if (zip_cd_next(&it, NULL, NULL) != 0) return -1;
    }
    return 0;
}

void zip_cd_iter_init(zip_cd_iter *it, zip_archive *za, uint32_t cd_offset) {
    it->za = za; it->off = cd_offset;
}

int zip_cd_next(zip_cd_iter *it, uint32_t *flags, uint32_t *attrs) {
    zip_archive *za = it->za;
    if (!za || (size_t)it->off + sizeof(cdfh_t) > za->size) return -1;
    const cdfh_t *c = (const cdfh_t *)(za->data + it->off);
    if (c->sig != CDFH_SIG) return -1;
    if (flags) *flags = c->flags;
    if (attrs) *attrs = c->external_attrs;
    size_t step = sizeof(cdfh_t) + c->name_len + c->extra_len + c->comment_len;
    if (step > za->size - it->off) return -1;
    it->off += (uint32_t)step;
    return 0;
}

int zip_entry_decode(zip_archive *za, int index, uint8_t **out,
                     size_t *out_len, uint32_t *crc) {
    *out = NULL;
    if (!za || index < 0 || index >= za->num_entries) return -1;
    struct zip_entry *e = &za->entries[index];
    if ((size_t)e->lh_offset > za->size || za->size - e->lh_offset < sizeof(lfh_t)) return -1;
    const lfh_t *l = (const lfh_t *)(za->data + e->lh_offset);
    if (l->sig != LFH_SIG) return -1;
    size_t off = (size_t)e->lh_offset + sizeof(lfh_t) + l->name_len + l->extra_len;
    if (off > za->size || e->comp_size > za->size - off) return -1;
    const uint8_t *data = za->data + off;
    size_t clen = e->comp_size, ulen = e->uncomp_size, n;
    if (l->flags & 1) return -4;
    if (ulen > ZIP_MAX_UNCOMPRESSED) return -2;
    uint8_t *buf;
    if (e->method == 0) {
        if (ulen > clen) return -1;
        buf = malloc(ulen ? ulen : 1); if (!buf) return -3;
        if (ulen) memcpy(buf, data, ulen);
        n = ulen;
    } else if (e->method == 8) {
        size_t got = 0;
        buf = zip_inflate_capped(data, clen, ulen, &got);
        if (!buf || got != ulen) { free(buf); return -1; }
        n = got;
    } else return -1;
    *out = buf; *out_len = n; *crc = zip_crc32(buf, n);
    return 0;
}

uint32_t zip_crc32(const void *buf, size_t len) {
    uint32_t table[256], c = 0xffffffffu;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t v = i;
        for (int k = 0; k < 8; k++) v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0);
        table[i] = v;
    }
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < len; i++) c = table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

int zip_name_unsafe(const char *name) {
    if (!name || !*name || name[0] == '/' || name[0] == '\\') return 1;
    if (((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= 'a' && name[0] <= 'z')) &&
        name[1] == ':') return 1;
    if (strchr(name, '\\')) return 1;
    for (const char *p = name; *p;) {
        while (*p == '/') p++;
        const char *s = p;
        while (*p && *p != '/') p++;
        if (p - s == 2 && s[0] == '.' && s[1] == '.') return 1;
    }
    return 0;
}

int zip_path_join(const char *root, const char *name, int strip, char *out, size_t cap) {
    if (!root || !out || cap == 0 || zip_name_unsafe(name)) return -1;
    out[0] = '\0'; size_t rl = strlen(root), o = rl;
    if (rl + 2 > cap) return -1;
    memcpy(out, root, rl);
    if (o && out[o - 1] != '/') out[o++] = '/';
    int comp = 0, wrote = 0;
    for (const char *p = name; *p;) {
        while (*p == '/') p++;
        const char *s = p;
        while (*p && *p != '/') p++;
        size_t l = (size_t)(p - s);
        if (l == 0 || (l == 1 && s[0] == '.')) continue;
        if (l == 2 && s[0] == '.' && s[1] == '.') return -1;
        if (comp++ < strip) continue;
        if (o + l + (wrote ? 2u : 1u) > cap) return -1;
        if (wrote) out[o++] = '/';
        memcpy(out + o, s, l); o += l; wrote = 1;
    }
    out[o] = '\0';
    return wrote ? 1 : 0;
}

static int make_dir(const char *path, unsigned mode) {
    if (mkdir(path, (mode_t)mode) == 0) return chmod(path, (mode_t)mode) == 0 ? 0 : -1;
    struct stat st;
    return errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode) ? 0 : -1;
}

int zip_mkdirs(const char *path, unsigned mode) {
    char tmp[4096];
    size_t n = path ? strlen(path) : 0;
    if (n == 0 || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0'; int rc = make_dir(tmp, mode); *p = '/';
        if (rc != 0) return -1;
    }
    return make_dir(tmp, mode);
}

int zip_path_inside(const char *dir, const char *out) {
    char d[4096], o[4096], tmp[4096], p[4096], *slash;
    if (!realpath(dir, d)) return 0;
    if (!realpath(out, o)) {
        if (snprintf(tmp, sizeof(tmp), "%s", out) >= (int)sizeof(tmp)) return 0;
        slash = strrchr(tmp, '/');
        if (slash) { *slash = '\0'; if (!tmp[0]) strcpy(tmp, "/"); } else strcpy(tmp, ".");
        if (!realpath(tmp, p)) return 0;
        if (snprintf(o, sizeof(o), "%s/%s", p, slash ? slash + 1 : out) >= (int)sizeof(o)) return 0;
    }
    size_t n = strlen(d);
    if (n == 1 && d[0] == '/') return 1;
    return strncmp(o, d, n) == 0 && (o[n] == '/' || o[n] == '\0');
}

int zip_write_atomic(const char *path, const uint8_t *data, size_t size, int overwrite) {
    char tmp[4200];
    if (snprintf(tmp, sizeof(tmp), "%s.tmpXXXXXX", path) >= (int)sizeof(tmp)) return -1;
    int fd = mkstemp(tmp);
    if (fd < 0) return -1;
    int ok = fchmod(fd, 0600) == 0;
    for (size_t off = 0; ok && off < size;) {
        size_t chunk = size - off; if (chunk > (1u << 20)) chunk = 1u << 20;
        ssize_t w = write(fd, data + off, chunk);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) ok = 0; else off += (size_t)w;
    }
    if (close(fd) != 0) ok = 0;
    if (!ok) { unlink(tmp); return -1; }
    if (overwrite) { if (rename(tmp, path) == 0) return 0; }
    else if (link(tmp, path) == 0) { unlink(tmp); return 0; }
    unlink(tmp); return -1;
}

int zip_entry_dir(zip_archive *za, int index, uint32_t attrs) {
    const char *n = zip_get_entry_name(za, index);
    size_t l = n ? strlen(n) : 0;
    return (l && n[l - 1] == '/') || (attrs & 0x10) || (((attrs >> 16) & 0170000) == 0040000);
}

int zip_entry_symlink(uint32_t attrs) {
    return ((attrs >> 16) & 0170000) == 0120000;
}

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

const char *zip_arg_str(cJSON *args, const char *key) {
    cJSON *o = cJSON_GetObjectItem(args, key);
    return o && cJSON_IsString(o) ? o->valuestring : NULL;
}

int zip_arg_int(cJSON *args, const char *key, int def) {
    cJSON *o = cJSON_GetObjectItem(args, key);
    if (o && cJSON_IsBool(o)) return cJSON_IsTrue(o) ? 1 : 0;
    return o && cJSON_IsNumber(o) ? o->valueint : def;
}

char *zip_json_take(cJSON *o) {
    if (!o) return strdup("{\"error\":\"out of memory\",\"rc\":-1}");
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s ? s : strdup("{\"error\":\"out of memory\",\"rc\":-1}");
}

char *zip_json_error(const char *fmt, ...) {
    char msg[1024]; va_list ap;
    va_start(ap, fmt); vsnprintf(msg, sizeof(msg), fmt, ap); va_end(ap);
    cJSON *o = cJSON_CreateObject();
    if (!o) return strdup("{\"error\":\"out of memory\",\"rc\":-1}");
    cJSON_AddStringToObject(o, "error", msg); cJSON_AddNumberToObject(o, "rc", -1);
    return zip_json_take(o);
}
