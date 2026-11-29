#include "cJSON.h"
#include "formats.h"
#include "mmap_file.h"
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct elf_src {
    const uint8_t *data; size_t size; ej_map map; zip_archive *za;
    void *heap; const char *path; const char *entry;
};
void elf_src_free(struct elf_src *s);

const char *elf_str_arg(cJSON *args, const char *key)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(args, key);
    return (v && cJSON_IsString(v) && v->valuestring && v->valuestring[0])
               ? v->valuestring : NULL;
}

int elf_int_arg(cJSON *args, const char *key, int def, int lo, int hi)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(args, key);
    double d = (v && cJSON_IsNumber(v)) ? v->valuedouble : (double)def;
    if (d != d) d = (double)def;
    if (d < lo) return lo;
    if (d > hi) return hi;
    return (int)d;
}

void elf_name(const char *src, char *dst, size_t cap)
{
    size_t i = 0;
    if (!dst || cap == 0) return;
    for (; src && src[i] && i + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
    }
    dst[i] = '\0';
}

char *elf_json_error(const char *fmt, ...)
{
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    cJSON *o = cJSON_CreateObject();
    if (!o) return strdup("{\"status\":1,\"error\":\"out of memory\"}");
    cJSON_AddNumberToObject(o, "status", 1);
    cJSON_AddStringToObject(o, "error", msg);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s ? s : strdup("{\"status\":1,\"error\":\"out of memory\"}");
}

char *elf_json_take(cJSON *o)
{
    char *s = o ? cJSON_PrintUnformatted(o) : NULL;
    cJSON_Delete(o);
    return s ? s : strdup("{\"status\":1,\"error\":\"out of memory\"}");
}

static int regular_file(const char *path, char *err, size_t cap)
{
    struct stat st;
    if (!path) { snprintf(err, cap, "Missing path"); return 0; }
    if (stat(path, &st) != 0) {
        snprintf(err, cap, "Cannot stat %s: %s", path, strerror(errno));
        return 0;
    }
    if (S_ISDIR(st.st_mode)) { snprintf(err, cap, "Is a directory: %s", path); return 0; }
    if (!S_ISREG(st.st_mode)) { snprintf(err, cap, "Not a regular file: %s", path); return 0; }
    return 1;
}

static int open_zip_entry(const char *archive, const char *entry,
                          struct elf_src *s, char *err, size_t cap)
{
    if (!entry || !entry[0]) {
        snprintf(err, cap, "Missing entry for archive: %s", archive);
        return 0;
    }
    size_t n = strlen(entry);
    if (entry[n - 1] == '/') { snprintf(err, cap, "Entry is a directory: %s", entry); return 0; }
    s->za = zip_open(archive);
    if (!s->za) { snprintf(err, cap, "Invalid or unreadable zip/APK: %s", archive); return 0; }
    int found = -1, count = zip_get_num_entries(s->za);
    for (int i = 0; i < count; i++) {
        const char *name = zip_get_entry_name(s->za, i);
        if (name && strcmp(name, entry) == 0) { found = i; break; }
    }
    if (found < 0) { snprintf(err, cap, "Entry not found: %s", entry); return 0; }
    s->heap = zip_extract_entry(s->za, found, &s->size);
    if (!s->heap) { snprintf(err, cap, "Cannot extract entry: %s", entry); return 0; }
    if (s->size == 0) { snprintf(err, cap, "Empty entry: %s", entry); return 0; }
    s->data = s->heap; s->path = archive; s->entry = entry;
    return 1;
}

struct elf_src *elf_src_open(cJSON *args, char *err, size_t cap)
{
    struct elf_src *s = calloc(1, sizeof(*s));
    if (!s) { snprintf(err, cap, "Out of memory"); return NULL; }
    const char *path = elf_str_arg(args, "path");
    const char *apk = elf_str_arg(args, "apk");
    const char *entry = elf_str_arg(args, "entry");
    const char *archive = apk ? apk : (path && entry ? path : NULL);
    int ok = 0;
    if (archive) {
        if (regular_file(archive, err, cap))
            ok = open_zip_entry(archive, entry, s, err, cap);
    } else if (!path) {
        snprintf(err, cap, "Missing path (or apk + entry)");
    } else if (regular_file(path, err, cap)) {
        int rc = ej_map_open(path, &s->map);
        if (rc == 0) {
            snprintf(err, cap, "Empty file: %s", path);
        } else if (rc < 0) {
            snprintf(err, cap, "Cannot open %s: %s", path, strerror(errno));
        } else {
            s->data = s->map.data; s->size = s->map.size;
            s->path = path; s->entry = "";
            ok = 1;
        }
    }
    if (!ok) { elf_src_free(s); return NULL; }
    return s;
}

void elf_src_free(struct elf_src *s)
{
    if (!s) return;
    free(s->heap); if (s->za) zip_close(s->za);
    ej_map_close(&s->map); free(s);
}

const uint8_t *elf_src_data(const struct elf_src *s) { return s ? s->data : NULL; }
size_t elf_src_size(const struct elf_src *s) { return s ? s->size : 0; }
const char *elf_src_path(const struct elf_src *s) { return s ? s->path : ""; }
const char *elf_src_entry(const struct elf_src *s) { return s ? s->entry : ""; }

/* strings */
typedef struct { char **slot; size_t cap; } str_set;

static uint64_t hash_str(const char *s)
{
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p;
        h *= 1099511628211ULL;
    }
    return h;
}

static char **set_probe(str_set *set, const char *s)
{
    size_t mask = set->cap - 1, i = (size_t)hash_str(s) & mask;
    while (set->slot[i] && strcmp(set->slot[i], s) != 0) i = (i + 1) & mask;
    return &set->slot[i];
}

static int printable(unsigned char c) { return c >= 0x20 && c <= 0x7e; }

static int has_text(const uint8_t *p, size_t n, const char *needle)
{
    size_t m = strlen(needle);
    if (m == 0) return 1;
    if (m > n) return 0;
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(p + i, needle, m) == 0) return 1;
    return 0;
}

static uint64_t start_offset(cJSON *args, size_t size)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(args, "offset");
    double d = 0;
    if (v && cJSON_IsNumber(v)) d = v->valuedouble;
    else if (v && cJSON_IsString(v) && v->valuestring) d = strtod(v->valuestring, NULL);
    if (!(d > 0)) return 0;
    return d >= (double)size ? size : (uint64_t)d;
}

char *execute_elf_strings(cJSON *args)
{
    char err[1024];
    struct elf_src *src = elf_src_open(args, err, sizeof(err));
    if (!src) return elf_json_error("%s", err);
    int minlen = elf_int_arg(args, "min", 4, 2, 256);
    int limit = elf_int_arg(args, "limit", 5000, 1, 50000);
    const char *filter = elf_str_arg(args, "filter");
    const uint8_t *data = elf_src_data(src);
    size_t size = elf_src_size(src), i = (size_t)start_offset(args, size);
    size_t emitted = 0, cap = 16;
    while (cap < (size_t)limit * 2 + 1) cap <<= 1;
    cJSON *out = cJSON_CreateObject(), *arr = cJSON_CreateArray();
    str_set set = { calloc(cap, sizeof(*set.slot)), cap };
    if (!out || !arr || !set.slot) {
        cJSON_Delete(out); cJSON_Delete(arr); free(set.slot);
        elf_src_free(src);
        return elf_json_error("Out of memory");
    }
    int failed = 0;
    while (i < size && emitted < (size_t)limit) {
        while (i < size && !printable(data[i])) i++;
        size_t start = i, len;
        while (i < size && printable(data[i])) i++;
        len = i - start;
        if (len < (size_t)minlen) continue;
        int spaces = 1;
        for (size_t k = 0; k < len; k++)
            if (data[start + k] != ' ') { spaces = 0; break; }
        if (spaces || (filter && !has_text(data + start, len, filter))) continue;
        char *tmp = malloc(len + 1);
        if (!tmp) { failed = 1; break; }
        memcpy(tmp, data + start, len);
        tmp[len] = '\0';
        char **slot = set_probe(&set, tmp);
        if (*slot) { free(tmp); continue; }
        cJSON *item = cJSON_CreateString(tmp);
        cJSON *ent = cJSON_CreateObject();
        free(tmp);
        if (!item || !ent) {
            cJSON_Delete(item); cJSON_Delete(ent); failed = 1; break;
        }
        char off[32];
        snprintf(off, sizeof(off), "0x%llx", (unsigned long long)start);
        *slot = item->valuestring;
        cJSON_AddStringToObject(ent, "offset", off);
        cJSON_AddItemToObject(ent, "text", item);
        cJSON_AddItemToArray(arr, ent);
        emitted++;
    }
    free(set.slot);
    elf_src_free(src);
    if (failed) {
        cJSON_Delete(out); cJSON_Delete(arr);
        return elf_json_error("Out of memory");
    }
    cJSON_AddNumberToObject(out, "status", 0);
    cJSON_AddNumberToObject(out, "count", (double)emitted);
    cJSON_AddItemToObject(out, "strings", arr);
    return elf_json_take(out);
}
