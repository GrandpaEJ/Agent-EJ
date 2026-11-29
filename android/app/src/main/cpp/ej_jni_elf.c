/* ELF analysis: report, sections, symbols and DT_NEEDED for a plain file or an
 * entry inside an archive. */
#include "ej_jni_util.h"
#include "elf.h"
#include "mmap_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Input lifetime: either a read-only mapping (plain file) or a heap copy of a
 * zip entry. `data` points into one of them and dies at elf_input_close(). */
typedef struct {
    ej_map map;
    uint8_t *entry;
    const uint8_t *data;
    size_t size;
} elf_input;

static int elf_input_open(const char *path, const char *entry, elf_input *in) {
    memset(in, 0, sizeof(*in));
    if (!path || !path[0]) return -1;
    if (entry && entry[0]) {
        in->entry = ej_read_zip_entry(path, entry, &in->size);
        if (!in->entry) return -1;
        in->data = in->entry;
        return 0;
    }
    /* An empty file maps to data=NULL/size=0, which elf_parse() rejects. */
    if (ej_map_open(path, &in->map) < 0) return -1;
    in->data = in->map.data;
    in->size = in->map.size;
    return 0;
}

static void elf_input_close(elf_input *in) {
    ej_map_close(&in->map);
    free(in->entry);
    memset(in, 0, sizeof(*in));
}

/* Copy a nullable JNI string into a stack buffer (NULL -> ""). Returns 0 on
 * success, -1 when the VM cannot give UTF chars or the value does not fit. */
static int jstr_copy(JNIEnv *env, jstring js, char *buf, size_t cap) {
    buf[0] = '\0';
    if (!js) return 0;
    const char *s = (*env)->GetStringUTFChars(env, js, NULL);
    if (!s) return -1;
    size_t n = strlen(s);
    if (n >= cap) {
        (*env)->ReleaseStringUTFChars(env, js, s);
        return -1;
    }
    memcpy(buf, s, n + 1);
    (*env)->ReleaseStringUTFChars(env, js, s);
    return 0;
}

/* Parse while keeping `in` open for the accessors. NULL after closing `in`. */
static elf_ctx *elf_open(const char *path, const char *entry, elf_input *in) {
    if (elf_input_open(path, entry, in) != 0) return NULL;
    elf_ctx *ctx = elf_parse(in->data, in->size);
    if (!ctx) elf_input_close(in);
    return ctx;
}

/* Copy an untrusted ELF string into dst, turning C0 controls (tab, newline,
 * CR, ESC, ...) into spaces so one entry cannot forge extra columns/lines.
 * Bytes >= 0x80 (UTF-8) are copied untouched. dst is always NUL-terminated;
 * returns bytes written, excluding the NUL, truncated to cap - 1. */
static size_t copy_clean(char *dst, size_t cap, const char *src) {
    size_t o = 0;
    if (!cap) return 0;
    for (size_t i = 0; src[i] && o + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[o++] = (c < 0x20) ? ' ' : (char)c;
    }
    dst[o] = '\0';
    return o;
}

static const char *bind_name(uint8_t b) {
    switch (b) {
    case 0:  return "LOCAL";
    case 1:  return "GLOBAL";
    case 2:  return "WEAK";
    case 10: return "GNU_UNIQUE";
    default: return "OTHER";
    }
}

static const char *sym_type_name(uint8_t t) {
    switch (t) {
    case 0:  return "NOTYPE";
    case 1:  return "OBJECT";
    case 2:  return "FUNC";
    case 3:  return "SECTION";
    case 4:  return "FILE";
    case 5:  return "COMMON";
    case 6:  return "TLS";
    case 10: return "GNU_IFUNC";
    default: return "OTHER";
    }
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_elfReport(JNIEnv *env, jobject thiz, jstring jpath,
                                          jstring jentry) {
    (void)thiz;
    char path[4096], entry[1024];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0 ||
        jstr_copy(env, jentry, entry, sizeof(entry)) != 0)
        return ej_jstr(env, "");

    elf_input in;
    elf_ctx *ctx = elf_open(path, entry, &in);
    if (!ctx) return ej_jstr(env, "");

    char *rep = elf_report(ctx);          /* malloc'd, may be NULL */
    jstring out = ej_jstr(env, rep);      /* NULL -> "" */
    free(rep);
    elf_free(ctx);
    elf_input_close(&in);
    return out;
}

JNIEXPORT jobjectArray JNICALL
Java_org_agentej_android_Native_elfSections(JNIEnv *env, jobject thiz, jstring jpath,
                                            jstring jentry) {
    (void)thiz;
    char path[4096], entry[1024];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0 ||
        jstr_copy(env, jentry, entry, sizeof(entry)) != 0)
        return NULL;

    elf_input in;
    elf_ctx *ctx = elf_open(path, entry, &in);
    if (!ctx) return NULL;

    int n = elf_section_count(ctx);
    if (n < 0) n = 0;
    const char **items = (const char **)calloc((size_t)n + 1, sizeof(char *));
    int kept = 0;
    for (int i = 0; items && i < n; i++) {
        /* sec_scratch is reused by the next call: format this one now. */
        const elf_section *s = elf_section_at(ctx, i);
        if (!s) continue;
        size_t need = strlen(s->name) + 160;
        char *line = (char *)malloc(need);
        if (!line) break;
        int p = snprintf(line, need, "%d\t", i);
        if (p < 0 || (size_t)p >= need) {
            free(line);
            break;
        }
        size_t at = (size_t)p + copy_clean(line + (size_t)p, need - (size_t)p, s->name);
        snprintf(line + at, need - at, "\t%u\t0x%llx\t0x%llx\t0x%llx\t0x%llx",
                 s->sh_type, (unsigned long long)s->addr,
                 (unsigned long long)s->offset, (unsigned long long)s->size,
                 (unsigned long long)s->flags);
        items[kept++] = line;
    }
    jobjectArray arr = items ? ej_jstr_array(env, items, kept) : NULL;
    for (int i = 0; i < kept; i++) free((void *)items[i]);
    free(items);
    elf_free(ctx);
    elf_input_close(&in);
    return arr;
}

JNIEXPORT jobjectArray JNICALL
Java_org_agentej_android_Native_elfSymbols(JNIEnv *env, jobject thiz, jstring jpath,
                                           jstring jentry, jint limit) {
    (void)thiz;
    char path[4096], entry[1024];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0 ||
        jstr_copy(env, jentry, entry, sizeof(entry)) != 0)
        return NULL;

    int max = (int)limit;
    if (max <= 0) max = 5000;
    if (max > 100000) max = 100000;

    elf_input in;
    elf_ctx *ctx = elf_open(path, entry, &in);
    if (!ctx) return NULL;

    int n = elf_symbol_count(ctx);
    if (n > max) n = max;
    if (n < 0) n = 0;
    const char **items = (const char **)calloc((size_t)n + 1, sizeof(char *));
    int kept = 0;
    for (int i = 0; items && i < n; i++) {
        /* sym_scratch is reused by the next call: format this one now. */
        const elf_symbol *s = elf_symbol_at(ctx, i);
        if (!s) continue;
        size_t need = strlen(s->name) + 128;
        char *line = (char *)malloc(need);
        if (!line) break;
        int p = snprintf(line, need, "%s\t%s\t0x%llx\t%llu\t",
                         bind_name(s->bind), sym_type_name(s->type),
                         (unsigned long long)s->value, (unsigned long long)s->size);
        if (p < 0 || (size_t)p >= need) {
            free(line);
            break;
        }
        copy_clean(line + (size_t)p, need - (size_t)p, s->name);
        items[kept++] = line;
    }
    jobjectArray arr = items ? ej_jstr_array(env, items, kept) : NULL;
    for (int i = 0; i < kept; i++) free((void *)items[i]);
    free(items);
    elf_free(ctx);
    elf_input_close(&in);
    return arr;
}

JNIEXPORT jobjectArray JNICALL
Java_org_agentej_android_Native_elfNeeded(JNIEnv *env, jobject thiz, jstring jpath,
                                          jstring jentry) {
    (void)thiz;
    char path[4096], entry[1024];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0 ||
        jstr_copy(env, jentry, entry, sizeof(entry)) != 0)
        return NULL;

    elf_input in;
    elf_ctx *ctx = elf_open(path, entry, &in);
    if (!ctx) return NULL;

    int n = elf_needed_count(ctx);
    if (n < 0) n = 0;
    /* A hostile .dynamic can advertise a huge DT_NEEDED list, and the core
     * accessor rescans from the start per index: cap both work and output. */
    if (n > 4096) n = 4096;
    /* Copy + sanitize each name; the mapped file itself is never modified. */
    const char **items = (const char **)calloc((size_t)n + 1, sizeof(char *));
    int kept = 0;
    for (int i = 0; items && i < n; i++) {
        const char *lib = elf_needed(ctx, i);
        if (!lib) continue;
        size_t len = strlen(lib);
        char *clean = (char *)malloc(len + 1);
        if (!clean) break;
        copy_clean(clean, len + 1, lib);
        items[kept++] = clean;
    }
    jobjectArray arr = items ? ej_jstr_array(env, items, kept) : NULL;
    for (int i = 0; i < kept; i++) free((void *)items[i]);
    free(items);
    elf_free(ctx);
    elf_input_close(&in);
    return arr;
}
