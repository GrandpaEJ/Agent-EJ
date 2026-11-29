/* dex_stats / dex_refs / dex_diff tools.  Input is a .dex or an APK (entry=
 * classesN.dex, default classes.dex / first root DEX).  All output is JSON. */
#include "tools_internal.h"
#include "formats.h"
#include "dex_analysis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEX_BYTES (256u * 1024u * 1024u)

typedef struct { uint8_t *p; size_t n; } din;

static const char *arg_str(cJSON *a, const char *k, const char *def) {
    cJSON *o = cJSON_GetObjectItem(a, k);
    return o && cJSON_IsString(o) ? o->valuestring : def;
}

static int arg_int(cJSON *a, const char *k, int def) {
    cJSON *o = cJSON_GetObjectItem(a, k);
    if (!o) return def;
    if (cJSON_IsNumber(o)) return (int)o->valuedouble;
    if (cJSON_IsString(o)) return atoi(o->valuestring);
    return def;
}

static char *jerr(const char *msg) {
    char buf[256];
    snprintf(buf, sizeof(buf), "{\"error\":\"%s\"}", msg);
    return strdup(buf);
}

static int is_root_dex(const char *n) {
    if (strncmp(n, "classes", 7) != 0) return 0;
    n += 7;
    while (*n >= '0' && *n <= '9') n++;
    return strcmp(n, ".dex") == 0;
}

static int load_dex(const char *path, const char *entry, din *out) {
    out->p = NULL; out->n = 0;
    zip_archive *za = zip_open(path);
    if (za) {
        int idx = -1, fallback = -1;
        for (int i = 0; i < zip_get_num_entries(za); i++) {
            const char *n = zip_get_entry_name(za, i);
            if (!n) continue;
            if (entry) {
                if (strcmp(n, entry) == 0) { idx = i; break; }
            } else if (is_root_dex(n)) {
                if (strcmp(n, "classes.dex") == 0) { idx = i; break; }
                if (fallback < 0) fallback = i;
            }
        }
        if (idx < 0) idx = fallback;
        if (idx >= 0) out->p = zip_extract_entry(za, idx, &out->n);
        zip_close(za);
        if (!out->p || !out->n || out->n > MAX_DEX_BYTES) {
            free(out->p); out->p = NULL; out->n = 0;
            return -1;
        }
        return 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long sz = ftell(f);
    if (sz <= 0 || (unsigned long)sz > MAX_DEX_BYTES ||
        fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
    out->p = malloc((size_t)sz);
    if (!out->p) { fclose(f); return -1; }
    out->n = fread(out->p, 1, (size_t)sz, f);
    fclose(f);
    if (out->n != (size_t)sz) { free(out->p); out->p = NULL; out->n = 0; return -1; }
    return 0;
}

static int resolve(cJSON *args, const char *const *keys, int nkeys,
                   const char *entry_key, din *out) {
    const char *path = NULL;
    for (int i = 0; i < nkeys && !path; i++) path = arg_str(args, keys[i], NULL);
    if (!path) return -1;
    return load_dex(path, arg_str(args, entry_key, NULL), out);
}

char *execute_dex_stats(cJSON *args) {
    din in;
    const char *keys[] = { "path", "apk" };
    if (resolve(args, keys, 2, "entry", &in))
        return jerr("cannot read DEX (path or apk+entry)");
    char *out = dex_stats_json(in.p, in.n);
    free(in.p);
    return out ? out : jerr("invalid or unsupported DEX");
}

char *execute_dex_refs(cJSON *args) {
    din in;
    const char *keys[] = { "path", "apk" };
    if (resolve(args, keys, 2, "entry", &in))
        return jerr("cannot read DEX (path or apk+entry)");
    /* dex_refs borrows in.p: keep it alive until after every query/JSON call. */
    dex_refs *r = dex_refs_open(in.p, in.n);
    if (!r) {
        free(in.p);
        return jerr("invalid or unsupported DEX");
    }

    const char *method = arg_str(args, "method", NULL);
    const char *find = arg_str(args, "find", NULL);
    if (!find) find = arg_str(args, "query", NULL);
    const char *cls = arg_str(args, "class", NULL);
    int limit = arg_int(args, "limit", 100);
    char *js = NULL;
    cJSON *res = cJSON_CreateObject();
    if (!res) {
        dex_refs_close(r);
        free(in.p);
        return jerr("out of memory");
    }
    const char *field = NULL;
    if (method) {
        uint32_t count = 0;
        dex_refs_method_callers(r, method, &count);
        cJSON_AddStringToObject(res, "method", method);
        cJSON_AddNumberToObject(res, "count", (double)count);
        js = dex_refs_callers_json(r, method, limit);
        field = "callers";
    } else if (find) {
        cJSON_AddStringToObject(res, "query", find);
        js = dex_refs_find_methods(r, find, limit);
        field = "methods";
    } else if (cls) {
        cJSON_AddStringToObject(res, "class", cls);
        js = dex_refs_callees_json(r, cls, limit);
        field = "methods";
    }
    if (!field) {
        cJSON_Delete(res);
        dex_refs_close(r);
        free(in.p);
        return jerr("need method=, find= or class= plus path/apk");
    }
    cJSON *arr = js ? cJSON_Parse(js) : NULL;
    free(js);
    if (!arr) arr = cJSON_CreateArray();
    cJSON_AddItemToObject(res, field, arr);
    char *out = cJSON_PrintUnformatted(res);
    cJSON_Delete(res);
    dex_refs_close(r);
    free(in.p);
    return out ? out : jerr("out of memory");
}

char *execute_dex_diff(cJSON *args) {
    din a, b;
    const char *ka[] = { "path" };
    const char *kb[] = { "path_b", "other", "b" };
    if (resolve(args, ka, 1, "entry", &a))
        return jerr("cannot read first DEX (path)");
    if (resolve(args, kb, 3, "entry_b", &b)) {
        free(a.p);
        return jerr("cannot read second DEX (path_b)");
    }
    char *out = dex_diff_json(a.p, a.n, b.p, b.n);
    free(a.p);
    free(b.p);
    return out ? out : jerr("invalid or unsupported DEX");
}
