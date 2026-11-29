/* Archive tools: list/extract TAR (and ZIP/GZIP transparently), create TAR or
 * TAR.GZ, and gzip-compress/decompress a single file.  Every return value is a
 * malloc'd JSON string owned by the caller; failures carry "status":-1. */
#include "tools.h"
#include "archive.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *arg_str(cJSON *args, const char *key) {
    cJSON *o = cJSON_GetObjectItem(args, key);
    return o && cJSON_IsString(o) ? o->valuestring : NULL;
}

static int arg_int(cJSON *args, const char *key, int def) {
    cJSON *o = cJSON_GetObjectItem(args, key);
    if (o && cJSON_IsBool(o)) return cJSON_IsTrue(o) ? 1 : 0;
    return o && cJSON_IsNumber(o) ? o->valueint : def;
}

static char *json_take(cJSON *o) {
    if (!o) return strdup("{\"error\":\"out of memory\",\"status\":-1}");
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s ? s : strdup("{\"error\":\"out of memory\",\"status\":-1}");
}

static char *json_error(const char *fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    cJSON *o = cJSON_CreateObject();
    if (!o) return strdup("{\"error\":\"out of memory\",\"status\":-1}");
    cJSON_AddStringToObject(o, "error", msg);
    cJSON_AddNumberToObject(o, "status", -1);
    return json_take(o);
}

static const char *kind_name(archive_kind k) {
    switch (k) {
        case ARCHIVE_ZIP: return "zip";
        case ARCHIVE_TAR: return "tar";
        case ARCHIVE_GZIP: return "gzip";
        default: return "unknown";
    }
}

static double file_size(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISREG(st.st_mode)
               ? (double)st.st_size : -1.0;
}

static int exists(const char *path) {
    struct stat st;
    return path && lstat(path, &st) == 0;
}

char *execute_archive_list(cJSON *args) {
    const char *path = arg_str(args, "path");
    if (!path) return json_error("Missing path");
    archive_kind kind = archive_detect(path);
    if (kind == ARCHIVE_UNKNOWN)
        return json_error("Unrecognised or unreadable archive: %s", path);
    archive_ctx *a = archive_open(path);
    if (!a) return json_error("Invalid archive: %s", path);
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    if (!o || !arr) {
        cJSON_Delete(o);
        cJSON_Delete(arr);
        archive_close(a);
        return json_error("Out of memory");
    }
    int n = archive_count(a);
    double total = 0;
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddStringToObject(o, "path", path);
    cJSON_AddStringToObject(o, "kind", kind_name(kind));
    cJSON_AddNumberToObject(o, "count", n);
    cJSON_AddItemToObject(o, "entries", arr);
    for (int i = 0; i < n; i++) {
        const char *name = archive_entry_name(a, i);
        size_t size = archive_entry_size(a, i);
        total += (double)size;
        cJSON *e = cJSON_CreateObject();
        if (!e) {
            cJSON_Delete(o);
            archive_close(a);
            return json_error("Out of memory");
        }
        cJSON_AddStringToObject(e, "name", name ? name : "");
        cJSON_AddNumberToObject(e, "size", (double)size);
        cJSON_AddBoolToObject(e, "dir", archive_entry_is_dir(a, i) != 0);
        cJSON_AddItemToArray(arr, e);
    }
    cJSON_AddNumberToObject(o, "total", total);
    archive_close(a);
    return json_take(o);
}

char *execute_archive_extract(cJSON *args) {
    const char *path = arg_str(args, "path");
    const char *out = arg_str(args, "out");
    if (!path || !out) return json_error("Missing path or out");
    int overwrite = arg_int(args, "overwrite", 0) ? 1 : 0;
    archive_kind kind = archive_detect(path);
    archive_ctx *a = archive_open(path);
    if (!a) return json_error("Unrecognised or unreadable archive: %s", path);
    archive_extract_stats st;
    int rc = archive_extract_all_stats(a, out, overwrite, &st);
    archive_close(a);
    if (rc != 0) return json_error("Cannot extract into: %s", out);
    cJSON *o = cJSON_CreateObject();
    if (!o) return json_error("Out of memory");
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddStringToObject(o, "path", path);
    cJSON_AddStringToObject(o, "out", out);
    cJSON_AddStringToObject(o, "kind", kind_name(kind));
    cJSON_AddNumberToObject(o, "files", st.files);
    cJSON_AddNumberToObject(o, "dirs", st.dirs);
    cJSON_AddNumberToObject(o, "skipped", st.skipped);
    cJSON_AddNumberToObject(o, "unsafe", st.unsafe);
    cJSON_AddNumberToObject(o, "bytes", (double)st.bytes);
    return json_take(o);
}

static int ends_with(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && strcmp(s + n - t, tail) == 0;
}

char *execute_archive_create(cJSON *args) {
    const char *dir = arg_str(args, "dir");
    const char *out = arg_str(args, "out");
    if (!dir || !out) return json_error("Missing dir or out");
    int gzip = arg_int(args, "gzip", -1);
    if (gzip < 0)
        gzip = ends_with(out, ".tar.gz") || ends_with(out, ".tgz") ||
               ends_with(out, ".gz");
    gzip = gzip ? 1 : 0;
    if (!arg_int(args, "overwrite", 0) && exists(out))
        return json_error("Output exists (set overwrite=1): %s", out);
    if (tar_create(dir, out, gzip) != 0)
        return json_error("Failed to create tar: %s", out);
    cJSON *o = cJSON_CreateObject();
    if (!o) return json_error("Out of memory");
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddStringToObject(o, "dir", dir);
    cJSON_AddStringToObject(o, "out", out);
    cJSON_AddStringToObject(o, "kind", gzip ? "tar.gz" : "tar");
    cJSON_AddNumberToObject(o, "bytes", file_size(out));
    return json_take(o);
}

char *execute_gzip_compress(cJSON *args) {
    const char *path = arg_str(args, "path");
    const char *out = arg_str(args, "out");
    if (!path || !out) return json_error("Missing path or out");
    if (!arg_int(args, "overwrite", 0) && exists(out))
        return json_error("Output exists (set overwrite=1): %s", out);
    double in_size = file_size(path);
    if (in_size < 0) return json_error("Not a readable file: %s", path);
    if (gzip_compress_file(path, out) != 0)
        return json_error("Failed to gzip: %s", path);
    cJSON *o = cJSON_CreateObject();
    if (!o) return json_error("Out of memory");
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddStringToObject(o, "path", path);
    cJSON_AddStringToObject(o, "out", out);
    cJSON_AddNumberToObject(o, "in_bytes", in_size);
    cJSON_AddNumberToObject(o, "out_bytes", file_size(out));
    return json_take(o);
}

char *execute_gzip_decompress(cJSON *args) {
    const char *path = arg_str(args, "path");
    const char *out = arg_str(args, "out");
    if (!path || !out) return json_error("Missing path or out");
    if (!arg_int(args, "overwrite", 0) && exists(out))
        return json_error("Output exists (set overwrite=1): %s", out);
    int cap = arg_int(args, "max_out", 0);
    size_t max_out = cap > 0 ? (size_t)cap : ARCHIVE_GZIP_MAX_OUT;
    if (gzip_decompress_file(path, out, max_out) != 0)
        return json_error("Invalid gzip or output over limit: %s", path);
    cJSON *o = cJSON_CreateObject();
    if (!o) return json_error("Out of memory");
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddStringToObject(o, "path", path);
    cJSON_AddStringToObject(o, "out", out);
    cJSON_AddNumberToObject(o, "bytes", file_size(out));
    return json_take(o);
}
