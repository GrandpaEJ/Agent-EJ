/*
 * tool_fileutil.c — cJSON wrappers for the native file utilities.
 *
 * Every tool returns a malloc'd JSON object with a numeric "status"
 * (0 = completed, 1 = argument/root failure).  Operation-level failures
 * (permissions, collisions, unreadable files) are reported as counters while
 * status stays 0.  Paths are checked with the shared sandbox helper.
 */
#include "tools_internal.h"
#include "fileutil.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static char *finish(cJSON *o) {
    if (!o) return NULL;
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

static char *err_json(const char *msg) {
    cJSON *o = cJSON_CreateObject(); if (!o) return NULL;
    cJSON_AddNumberToObject(o, "status", 1);
    cJSON_AddStringToObject(o, "error", msg ? msg : "fileutil failed");
    return finish(o);
}

static const char *arg_str(cJSON *a, const char *name) {
    cJSON *v = cJSON_GetObjectItem(a, name);
    if (!v || !cJSON_IsString(v) || !v->valuestring) return NULL;
    return v->valuestring;
}

static int arg_bool(cJSON *a, const char *name) {
    cJSON *v = cJSON_GetObjectItem(a, name);
    if (!v) return 0;
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v) ? 1 : 0;
    if (cJSON_IsNumber(v)) return v->valuedouble != 0.0;
    if (cJSON_IsString(v) && v->valuestring)
        return strcmp(v->valuestring, "true") == 0 ||
               strcmp(v->valuestring, "1") == 0;
    return 0;
}

static int arg_int(cJSON *a, const char *name, int def, int lo, int hi) {
    cJSON *v = cJSON_GetObjectItem(a, name);
    if (!v || !cJSON_IsNumber(v) || !isfinite(v->valuedouble)) return def;
    double d = v->valuedouble;
    return d <= (double)lo ? lo : d >= (double)hi ? hi : (int)d;
}

static long arg_long(cJSON *a, const char *name, long def) {
    cJSON *v = cJSON_GetObjectItem(a, name);
    if (!v) return def;
    if (cJSON_IsNumber(v) && isfinite(v->valuedouble) && v->valuedouble >= (double)LONG_MIN && v->valuedouble <= (double)LONG_MAX) return (long)v->valuedouble;
    if (cJSON_IsString(v) && v->valuestring) {
        char *end = NULL; errno = 0;
        long r = strtol(v->valuestring, &end, 10);
        if (errno == 0 && end && *end == '\0') return r;
    }
    return def;
}

static uint64_t arg_u64(cJSON *a, const char *name, uint64_t def) {
    cJSON *v = cJSON_GetObjectItem(a, name);
    if (!v) return def;
    if (cJSON_IsNumber(v)) {
        double d = v->valuedouble; if (!isfinite(d) || d < 0.0 || d > 18446744073709551615.0) return def;
        return (uint64_t)d;
    }
    if (cJSON_IsString(v) && v->valuestring) {
        char *end = NULL; errno = 0;
        unsigned long long r = strtoull(v->valuestring, &end, 10);
        if (errno == 0 && end && *end == '\0' && v->valuestring[0] != '-')
            return (uint64_t)r;
    }
    return def;
}

static unsigned parse_algos(cJSON *a) {
    cJSON *v = cJSON_GetObjectItem(a, "algorithms");
    if (!v) v = cJSON_GetObjectItem(a, "algo");
    if (!v) return FU_HASH_ALL;
    if (cJSON_IsNumber(v)) {
        double d = v->valuedouble;
        if (!isfinite(d) || d < 0.0 || d > (double)FU_HASH_ALL) return 0;
        unsigned m = (unsigned)d;
        return m & FU_HASH_ALL;
    }
    if (!cJSON_IsString(v) || !v->valuestring) return 0;
    if (!*v->valuestring || strcmp(v->valuestring, "all") == 0) return FU_HASH_ALL;
    char buf[128]; snprintf(buf, sizeof(buf), "%s", v->valuestring);
    unsigned mask = 0; char *save = NULL;
    for (char *t = strtok_r(buf, ", +|", &save); t; t = strtok_r(NULL, ", +|", &save)) {
        if (strcmp(t, "md5") == 0) mask |= FU_HASH_MD5;
        else if (strcmp(t, "sha1") == 0) mask |= FU_HASH_SHA1;
        else if (strcmp(t, "sha256") == 0) mask |= FU_HASH_SHA256;
        else if (strcmp(t, "crc32") == 0) mask |= FU_HASH_CRC32;
        else return 0;
    }
    return mask;
}

static int octal_text(const char *s) {
    if (!*s) return 0;
    for (; *s; s++) if (*s < '0' || *s > '7') return 0;
    return 1;
}

/*
 * Strings are octal text (optional leading 0).  Numbers are first treated as
 * octal digit text (755 -> 0755).  If that fails, the value came from a CLI
 * base-0 parse of a leading-zero literal (0755 -> 493), so use it as bits;
 * all-8/9 strings such as 999 are still rejected as bad octal.
 */
static int parse_mode(cJSON *a, unsigned *out, char *err, size_t cap) {
    cJSON *v = cJSON_GetObjectItem(a, "mode");
    char buf[32]; const char *s = NULL; int numeric = 0;
    if (!v) { snprintf(err, cap, "missing mode"); return 0; }
    if (cJSON_IsString(v) && v->valuestring) s = v->valuestring;
    else if (cJSON_IsNumber(v) && isfinite(v->valuedouble)) {
        double d = v->valuedouble;
        if (d < 0 || d > 07777 || (double)(long)d != d) { snprintf(err, cap, "mode out of range (0..07777)"); return 0; }
        snprintf(buf, sizeof(buf), "%ld", (long)d); s = buf; numeric = 1;
    } else { snprintf(err, cap, "mode must be a number or octal string"); return 0; }
    if (*s == '0') s++;
    if (!*s) { *out = 0; return 1; }
    if (octal_text(s)) {
        unsigned long m = strtoul(s, NULL, 8);
        if (m > 07777) { snprintf(err, cap, "mode out of range (max 07777)"); return 0; }
        *out = (unsigned)m; return 1;
    }
    if (numeric) {
        int only89 = 1;
        for (const char *p = buf; *p; p++) if (*p != '8' && *p != '9') { only89 = 0; break; }
        if (!only89) { *out = (unsigned)(long)v->valuedouble; return 1; }
    }
    snprintf(err, cap, "invalid mode: use octal digits 0-7 (e.g. 755 or 0755)");
    return 0;
}

char *execute_hash_file(cJSON *args) {
    const char *path = arg_str(args, "path");
    if (!path || !is_path_safe(path)) return err_json("missing or unsafe path");
    unsigned algos = parse_algos(args);
    if (!algos) return err_json("unknown hash algorithm");
    char text[FU_HASH_TEXT_MAX];
    if (hash_file(path, algos, text, sizeof(text)) != 0)
        return err_json("cannot hash file");

    cJSON *o = cJSON_CreateObject(); if (!o) return NULL;
    cJSON_AddNumberToObject(o, "status", 0); cJSON_AddStringToObject(o, "path", path);
    struct stat sb;
    if (lstat(path, &sb) == 0 && sb.st_size >= 0) cJSON_AddNumberToObject(o, "size", (double)sb.st_size);
    char *save = NULL;
    for (char *t = strtok_r(text, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
        char *eq = strchr(t, '=');
        if (!eq) continue;
        *eq = '\0'; cJSON_AddStringToObject(o, t, eq + 1);
    }
    return finish(o);
}

char *execute_batch_rename(cJSON *args) {
    const char *dir = arg_str(args, "dir");
    if (!dir || !is_path_safe(dir)) return err_json("missing or unsafe dir");
    const char *pattern = arg_str(args, "pattern"), *replacement = arg_str(args, "replacement");
    const char *prefix = arg_str(args, "prefix"), *suffix = arg_str(args, "suffix");
    int start = arg_int(args, "start", 1, INT_MIN, INT_MAX);
    int dry = arg_bool(args, "dry_run"), recursive = arg_bool(args, "recursive");
    fu_rename_stats st; char *report = NULL;
    int rc = batch_rename(dir, pattern, replacement, prefix, suffix,
                          start, dry, recursive, &st, &report);
    if (rc != 0) return report ? report : err_json("batch rename failed");
    return report ? report : err_json("out of memory");
}

char *execute_chmod_path(cJSON *args) {
    const char *path = arg_str(args, "path");
    if (!path || !is_path_safe(path)) return err_json("missing or unsafe path");
    unsigned mode;
    char merr[128];
    if (!parse_mode(args, &mode, merr, sizeof(merr))) return err_json(merr);
    int recursive = arg_bool(args, "recursive");
    fu_perm_stats st;
    if (chmod_path(path, mode, recursive, &st) != 0)
        return err_json("cannot chmod path");

    cJSON *o = cJSON_CreateObject(); if (!o) return NULL;
    cJSON_AddNumberToObject(o, "status", 0); cJSON_AddStringToObject(o, "path", path);
    char mstr[16]; snprintf(mstr, sizeof(mstr), "%04o", mode);
    cJSON_AddStringToObject(o, "mode", mstr); cJSON_AddBoolToObject(o, "recursive", recursive != 0);
    cJSON_AddNumberToObject(o, "changed", (double)st.changed);
    cJSON_AddNumberToObject(o, "failed", (double)st.failed);
    cJSON_AddNumberToObject(o, "skipped", (double)st.skipped);
    return finish(o);
}

char *execute_chown_path(cJSON *args) {
    const char *path = arg_str(args, "path");
    if (!path || !is_path_safe(path)) return err_json("missing or unsafe path");
    cJSON *uv = cJSON_GetObjectItem(args, "uid");
    if (!uv) return err_json("missing uid");
    long uid = arg_long(args, "uid", -2);
    long gid = arg_long(args, "gid", -1);
    if (uid < -1 || gid < -1) return err_json("invalid uid or gid");
    int recursive = arg_bool(args, "recursive");
    fu_perm_stats st;
    if (chown_path(path, uid, gid, recursive, &st) != 0)
        return err_json("cannot chown path");

    cJSON *o = cJSON_CreateObject(); if (!o) return NULL;
    cJSON_AddNumberToObject(o, "status", 0); cJSON_AddStringToObject(o, "path", path);
    cJSON_AddNumberToObject(o, "uid", (double)uid); cJSON_AddNumberToObject(o, "gid", (double)gid);
    cJSON_AddBoolToObject(o, "recursive", recursive != 0);
    cJSON_AddNumberToObject(o, "changed", (double)st.changed);
    cJSON_AddNumberToObject(o, "failed", (double)st.failed);
    cJSON_AddNumberToObject(o, "skipped", (double)st.skipped);
    return finish(o);
}

char *execute_find_duplicates(cJSON *args) {
    const char *root = arg_str(args, "root");
    if (!root) root = arg_str(args, "path");
    if (!root || !is_path_safe(root)) return err_json("missing or unsafe root");
    uint64_t min_size = arg_u64(args, "min_size", 1);
    size_t max_files = (size_t)arg_u64(args, "max_files", 10000);
    char *report = NULL;
    if (find_duplicates(root, min_size, max_files, &report) != 0)
        return report ? report : err_json("duplicate scan failed");
    return report ? report : err_json("out of memory");
}

char *execute_disk_usage(cJSON *args) {
    const char *root = arg_str(args, "root");
    if (!root) root = arg_str(args, "path");
    if (!root || !is_path_safe(root)) return err_json("missing or unsafe root");
    int depth = arg_int(args, "depth", 1, 0, 64);
    int limit = arg_int(args, "limit", 20, 1, 1000);
    char *report = NULL;
    if (disk_usage(root, depth, limit, &report) != 0)
        return report ? report : err_json("disk usage failed");
    return report ? report : err_json("out of memory");
}

char *execute_split_file(cJSON *args) {
    const char *path = arg_str(args, "path");
    const char *prefix = arg_str(args, "out_prefix");
    if (!path || !prefix || !is_path_safe(path) || !is_path_safe(prefix))
        return err_json("missing or unsafe path");
    uint64_t chunk = arg_u64(args, "chunk_size", 0);
    if (chunk == 0) return err_json("chunk_size must be positive");
    unsigned parts = 0; uint64_t bytes = 0; char err[256];
    if (split_file(path, prefix, chunk, &parts, &bytes, err, sizeof(err)) != 0)
        return err_json(err[0] ? err : "split failed");

    cJSON *o = cJSON_CreateObject(); if (!o) return NULL;
    cJSON_AddNumberToObject(o, "status", 0); cJSON_AddStringToObject(o, "path", path);
    cJSON_AddStringToObject(o, "out_prefix", prefix);
    cJSON_AddNumberToObject(o, "chunk_size", (double)chunk);
    cJSON_AddNumberToObject(o, "parts", parts); cJSON_AddNumberToObject(o, "bytes", (double)bytes);
    return finish(o);
}

char *execute_join_file(cJSON *args) {
    const char *prefix = arg_str(args, "prefix");
    const char *out_path = arg_str(args, "out");
    if (!prefix || !out_path || !is_path_safe(prefix) || !is_path_safe(out_path))
        return err_json("missing or unsafe path");
    int parts = arg_int(args, "parts", 0, 0, 100000);
    if (parts < 1) return err_json("parts must be positive");
    uint64_t bytes = 0; char err[256];
    if (join_file(prefix, out_path, (unsigned)parts, &bytes, err, sizeof(err)) != 0)
        return err_json(err[0] ? err : "join failed");

    cJSON *o = cJSON_CreateObject(); if (!o) return NULL;
    cJSON_AddNumberToObject(o, "status", 0); cJSON_AddStringToObject(o, "prefix", prefix);
    cJSON_AddStringToObject(o, "out", out_path);
    cJSON_AddNumberToObject(o, "parts", parts); cJSON_AddNumberToObject(o, "bytes", (double)bytes);
    return finish(o);
}
