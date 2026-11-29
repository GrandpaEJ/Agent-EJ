#include "tools.h"
#include "tool_zip_internal.h"
#include "../formats/zip/format_zip_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Every execute_zip_* return value is malloc'd; the caller owns and frees it. */

char *execute_zip_list(cJSON *args) {
    const char *path = zip_arg_str(args, "path");
    if (!path) return zip_json_error("Missing path");
    zip_archive *za = zip_open(path);
    if (!za) return zip_json_error("Invalid or unreadable zip: %s", path);
    int n = zip_get_num_entries(za);
    if (n <= 0) { zip_close(za); return zip_json_error("Empty or invalid zip archive: %s", path); }
    zip_meta_t m;
    if (zip_meta_scan(za, &m) != 0 || m.zip64) { zip_close(za); return zip_json_error("Invalid or unsupported zip archive: %s", path); }
    zip_cd_iter it; zip_cd_iter_init(&it, za, m.cd_offset);
    cJSON *o = cJSON_CreateObject(), *arr = cJSON_CreateArray();
    if (!o || !arr) { cJSON_Delete(o); cJSON_Delete(arr); zip_close(za); return zip_json_error("Out of memory"); }
    cJSON_AddStringToObject(o, "path", path); cJSON_AddNumberToObject(o, "count", n);
    cJSON_AddItemToObject(o, "entries", arr);
    for (int i = 0; i < n; i++) {
        const char *name = zip_get_entry_name(za, i);
        struct zip_entry *e = &za->entries[i];
        uint32_t attrs = 0; zip_cd_next(&it, NULL, &attrs);
        char hex[9]; snprintf(hex, sizeof(hex), "%08x", e->crc32);
        cJSON *itj = cJSON_CreateObject();
        if (!itj) { cJSON_Delete(o); zip_close(za); return zip_json_error("Out of memory"); }
        cJSON_AddStringToObject(itj, "name", name ? name : "");
        cJSON_AddNumberToObject(itj, "size", (double)e->uncomp_size);
        cJSON_AddNumberToObject(itj, "compressed", (double)e->comp_size);
        cJSON_AddNumberToObject(itj, "method", e->method);
        cJSON_AddStringToObject(itj, "crc32", hex);
        cJSON_AddBoolToObject(itj, "dir", zip_entry_dir(za, i, attrs));
        cJSON_AddItemToArray(arr, itj);
    }
    zip_close(za);
    return zip_json_take(o);
}

static int cmp_names(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

char *execute_zip_info(cJSON *args) {
    const char *path = zip_arg_str(args, "path");
    if (!path) return zip_json_error("Missing path");
    zip_archive *za = zip_open(path);
    if (!za) return zip_json_error("Invalid or unreadable zip: %s", path);
    zip_meta_t m;
    if (zip_meta_scan(za, &m) != 0) { zip_close(za); return zip_json_error("Unreadable zip central directory: %s", path); }
    int n = zip_get_num_entries(za);
    uint64_t uncompressed = 0, compressed = 0;
    int encrypted = 0, unsafe = 0, dirs = 0;
    const char **names = n > 0 ? malloc((size_t)n * sizeof(*names)) : NULL;
    size_t dn = 0;
    zip_cd_iter it; zip_cd_iter_init(&it, za, m.cd_offset);
    for (int i = 0; i < n; i++) {
        const char *name = zip_get_entry_name(za, i);
        struct zip_entry *e = &za->entries[i];
        uint32_t flags = 0, attrs = 0;
        zip_cd_next(&it, &flags, &attrs);
        uncompressed += e->uncomp_size; compressed += e->comp_size;
        if (flags & 1) encrypted++;
        if (!name) continue;
        if (zip_name_unsafe(name)) unsafe++;
        if (zip_entry_dir(za, i, attrs)) dirs++;
        if (names && *name) names[dn++] = name;
    }
    cJSON *dups = cJSON_CreateArray();
    if (names && dn > 1) {
        qsort(names, dn, sizeof(*names), cmp_names);
        for (size_t i = 1; i < dn; i++) {
            if (strcmp(names[i], names[i - 1]) != 0) continue;
            if (i > 1 && strcmp(names[i - 1], names[i - 2]) == 0) continue;
            cJSON_AddItemToArray(dups, cJSON_CreateString(names[i]));
        }
    }
    free(names);
    cJSON *o = cJSON_CreateObject();
    if (!o) { cJSON_Delete(dups); zip_close(za); return zip_json_error("Out of memory"); }
    cJSON_AddStringToObject(o, "path", path); cJSON_AddNumberToObject(o, "count", n);
    cJSON_AddNumberToObject(o, "total_uncompressed", (double)uncompressed);
    cJSON_AddNumberToObject(o, "total_compressed", (double)compressed);
    cJSON_AddNumberToObject(o, "ratio", uncompressed ? (double)compressed / (double)uncompressed : 0.0);
    cJSON_AddNumberToObject(o, "eocd_offset", (double)m.eocd_offset);
    cJSON_AddNumberToObject(o, "central_dir_offset", (double)m.cd_offset);
    cJSON_AddNumberToObject(o, "central_dir_size", (double)m.cd_size);
    char *comment = malloc((size_t)m.comment_len + 1);
    if (comment) {
        if (m.comment_len) memcpy(comment, m.comment, m.comment_len);
        comment[m.comment_len] = '\0';
        cJSON_AddStringToObject(o, "comment", comment); free(comment);
    }
    cJSON_AddItemToObject(o, "duplicates", dups);
    cJSON_AddBoolToObject(o, "zip64", m.zip64);
    cJSON_AddNumberToObject(o, "encrypted", encrypted);
    cJSON_AddNumberToObject(o, "unsafe_paths", unsafe);
    cJSON_AddNumberToObject(o, "dirs", dirs);
    cJSON_AddNumberToObject(o, "rc", 0);
    zip_close(za);
    return zip_json_take(o);
}

char *execute_zip_extract(cJSON *args) {
    const char *path = zip_arg_str(args, "path"), *out = zip_arg_str(args, "out");
    if (!path || !out) return zip_json_error("Missing path or out");
    const char *want = zip_arg_str(args, "entry");
    int strip = zip_arg_int(args, "strip", 0), overwrite = zip_arg_int(args, "overwrite", 0);
    if (strip < 0) strip = 0;
    zip_archive *za = zip_open(path);
    if (!za) return zip_json_error("Invalid or unreadable zip: %s", path);
    zip_meta_t m;
    if (zip_meta_scan(za, &m) != 0 || m.zip64) { zip_close(za); return zip_json_error("Invalid or unsupported zip: %s", path); }
    if (zip_mkdirs(out, 0700) != 0) { zip_close(za); return zip_json_error("Cannot create output directory: %s", out); }
    zip_cd_iter it; zip_cd_iter_init(&it, za, m.cd_offset);
    int n = zip_get_num_entries(za);
    long files = 0, skipped = 0, dirs = 0, unsafe = 0;
    uint64_t bytes = 0;
    int found = want ? 0 : 1;
    for (int i = 0; i < n; i++) {
        const char *name = zip_get_entry_name(za, i);
        uint32_t attrs = 0; zip_cd_next(&it, NULL, &attrs);
        if (!name) { skipped++; continue; }
        if (want && strcmp(name, want) != 0) continue;
        found = 1;
        if (zip_entry_symlink(attrs) || zip_name_unsafe(name)) {
            unsafe++; skipped++; continue;
        }
        char full[4096];
        int pr = zip_path_join(out, name, strip, full, sizeof(full));
        if (pr < 0) { unsafe++; skipped++; continue; }
        if (pr == 0) { skipped++; continue; }
        if (zip_entry_dir(za, i, attrs)) {
            if (zip_mkdirs(full, 0700) == 0) dirs++; else skipped++;
            continue;
        }
        struct stat st;
        if (lstat(full, &st) == 0 && (!overwrite || S_ISDIR(st.st_mode))) { skipped++; continue; }
        char parent[4096];
        int pl = snprintf(parent, sizeof(parent), "%s", full);
        if (pl < 0 || (size_t)pl >= sizeof(parent)) { skipped++; continue; }
        char *slash = strrchr(parent, '/');
        if (slash) *slash = '\0';
        if (slash && zip_mkdirs(parent[0] ? parent : "/", 0700) != 0) { skipped++; continue; }
        uint8_t *data = NULL; size_t sz = 0; uint32_t crc = 0;
        int dr = zip_entry_decode(za, i, &data, &sz, &crc);
        if (dr != 0 || crc != za->entries[i].crc32) { free(data); skipped++; continue; }
        int wr = zip_write_atomic(full, data, sz, overwrite);
        free(data);
        if (wr != 0) { skipped++; continue; }
        files++; bytes += sz;
    }
    zip_close(za);
    if (!found) return zip_json_error("Entry not found: %s", want);
    cJSON *o = cJSON_CreateObject();
    if (!o) return zip_json_error("Out of memory");
    cJSON_AddNumberToObject(o, "rc", 0); cJSON_AddStringToObject(o, "path", path);
    cJSON_AddStringToObject(o, "out", out);
    cJSON_AddNumberToObject(o, "files", (double)files);
    cJSON_AddNumberToObject(o, "skipped", (double)skipped);
    cJSON_AddNumberToObject(o, "bytes", (double)bytes);
    cJSON_AddNumberToObject(o, "dirs", (double)dirs);
    cJSON_AddNumberToObject(o, "unsafe", (double)unsafe);
    return zip_json_take(o);
}

char *execute_zip_create(cJSON *args) {
    const char *dir = zip_arg_str(args, "dir"), *out = zip_arg_str(args, "out");
    if (!dir || !out) return zip_json_error("Missing dir or out");
    int compress = zip_arg_int(args, "compress", 1) ? 1 : 0;
    int align = zip_arg_int(args, "align", 0);
    if (align < 0) align = 0;
    if (align > 4096) align = 4096;
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode))
        return zip_json_error("Not a directory: %s", dir);
    if (zip_path_inside(dir, out))
        return zip_json_error("Refusing to write archive inside input directory: %s", out);
    zip_writer *zw = zip_writer_open(out);
    if (!zw) return zip_json_error("Cannot open output archive: %s", out);
    zip_add_stats stats;
    int rc = zip_add_tree(zw, dir, compress, align, &stats);
    if (zip_writer_close(zw) != 0) rc = -1;
    if (rc != 0) { unlink(out); return zip_json_error("Failed to create zip: %s", out); }
    cJSON *o = cJSON_CreateObject();
    if (!o) return zip_json_error("Out of memory");
    cJSON_AddNumberToObject(o, "rc", 0); cJSON_AddStringToObject(o, "dir", dir);
    cJSON_AddStringToObject(o, "out", out);
    cJSON_AddNumberToObject(o, "files", (double)stats.added);
    cJSON_AddNumberToObject(o, "skipped", (double)stats.skipped);
    cJSON_AddNumberToObject(o, "bytes", (double)stats.bytes);
    cJSON_AddNumberToObject(o, "compress", compress); cJSON_AddNumberToObject(o, "align", align);
    return zip_json_take(o);
}

char *execute_zip_test(cJSON *args) {
    const char *path = zip_arg_str(args, "path");
    if (!path) return zip_json_error("Missing path");
    zip_archive *za = zip_open(path);
    if (!za) return zip_json_error("Invalid or unreadable zip: %s", path);
    int n = zip_get_num_entries(za);
    if (n <= 0) { zip_close(za); return zip_json_error("Empty or invalid zip archive: %s", path); }
    zip_meta_t m;
    if (zip_meta_scan(za, &m) != 0 || m.zip64) { zip_close(za); return zip_json_error("Invalid or unsupported zip archive: %s", path); }
    cJSON *bad = cJSON_CreateArray();
    int ok = 0, badn = 0;
    for (int i = 0; i < n; i++) {
        const char *name = zip_get_entry_name(za, i);
        const char *why = NULL;
        size_t l = name ? strlen(name) : 0;
        if (!name) {
            why = "invalid entry name";
        } else if (l && name[l - 1] == '/') {
            ok++; continue;
        } else if (za->entries[i].uncomp_size > ZIP_MAX_UNCOMPRESSED) {
            why = "uncompressed size exceeds 1 GiB";
        } else {
            uint8_t *data = NULL; size_t sz = 0; uint32_t crc = 0;
            int r = zip_entry_decode(za, i, &data, &sz, &crc);
            if (r == 0 && crc == za->entries[i].crc32) ok++;
            else if (r == -4) why = "encrypted entry";
            else if (r == -2) why = "uncompressed size exceeds 1 GiB";
            else if (r == -3) why = "out of memory";
            else if (r == 0) why = "CRC mismatch";
            else if (za->entries[i].method != 0 && za->entries[i].method != 8)
                why = "unsupported compression method";
            else why = "corrupt data or size mismatch";
            free(data);
        }
        if (!why) continue;
        badn++;
        cJSON *it = cJSON_CreateObject();
        if (it) { cJSON_AddStringToObject(it, "name", name ? name : "");
            cJSON_AddStringToObject(it, "reason", why); cJSON_AddItemToArray(bad, it); }
    }
    cJSON *o = cJSON_CreateObject();
    if (!o) { cJSON_Delete(bad); zip_close(za); return zip_json_error("Out of memory"); }
    cJSON_AddNumberToObject(o, "rc", badn ? 1 : 0);
    cJSON_AddStringToObject(o, "path", path);
    cJSON_AddNumberToObject(o, "count", n); cJSON_AddNumberToObject(o, "ok", ok);
    cJSON_AddNumberToObject(o, "bad_count", badn);
    cJSON_AddItemToObject(o, "bad", bad);
    zip_close(za);
    return zip_json_take(o);
}
