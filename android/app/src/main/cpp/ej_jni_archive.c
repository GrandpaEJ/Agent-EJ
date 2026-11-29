/* Archive bridge: TAR/GZIP (and ZIP) detect, list, extract, create and gzip a
 * single file.  Content is parsed in the core; this file only copies paths,
 * formats rows and frees every core allocation. */
#include "ej_jni_util.h"
#include "archive.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* A hostile TAR can advertise one entry per 512 bytes; cap the row array so a
 * huge archive cannot exhaust the Java heap through list+strings. */
#define ARCHIVE_LIST_MAX 100000

/* Copy a nullable JNI string into a stack buffer (NULL -> "").  Returns 0 on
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

static const char *kind_name(archive_kind k) {
    switch (k) {
    case ARCHIVE_ZIP:  return "zip";
    case ARCHIVE_TAR:  return "tar";
    case ARCHIVE_GZIP: return "gzip";
    default:           return "unknown";
    }
}

/* Turn C0 controls (tab, newline, ESC, ...) into spaces so one entry name
 * cannot forge extra columns or lines in a list row.  Bytes >= 0x80 (UTF-8)
 * are copied untouched; dst is always NUL-terminated. */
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

static unsigned long long file_size(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0 ? (unsigned long long)st.st_size : 0;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_archiveKind(JNIEnv *env, jobject thiz, jstring jpath) {
    (void)thiz;
    char path[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return ej_jstr(env, "unknown");
    return ej_jstr(env, kind_name(archive_detect(path)));
}

JNIEXPORT jobjectArray JNICALL
Java_org_agentej_android_Native_archiveList(JNIEnv *env, jobject thiz, jstring jpath) {
    (void)thiz;
    char path[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0) return NULL;

    archive_ctx *a = archive_open(path);
    if (!a) return NULL;
    int n = archive_count(a);
    if (n < 0) n = 0;
    if (n > ARCHIVE_LIST_MAX) n = ARCHIVE_LIST_MAX;

    const char **items = (const char **)calloc((size_t)n + 1, sizeof(char *));
    int kept = 0;
    for (int i = 0; items && i < n; i++) {
        const char *name = archive_entry_name(a, i);
        if (!name) continue;
        size_t need = strlen(name) + 48;
        char *line = (char *)malloc(need);
        if (!line) break;
        int p = snprintf(line, need, "%d\t", i);
        if (p < 0 || (size_t)p >= need) {
            free(line);
            break;
        }
        size_t at = (size_t)p + copy_clean(line + (size_t)p, need - (size_t)p, name);
        snprintf(line + at, need - at, "\t%zu\t%d", archive_entry_size(a, i),
                 archive_entry_is_dir(a, i) ? 1 : 0);
        items[kept++] = line;
    }

    jobjectArray arr = items ? ej_jstr_array(env, items, kept) : NULL;
    for (int i = 0; i < kept; i++) free((void *)items[i]);
    free(items);
    archive_close(a);
    return arr;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_archiveExtract(JNIEnv *env, jobject thiz, jstring jpath,
                                               jstring jout) {
    (void)thiz;
    char path[4096], out[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return ej_jresult(env, -1, "archive path too long");
    if (jstr_copy(env, jout, out, sizeof(out)) != 0)
        return ej_jresult(env, -1, "output path too long");
    if (!path[0] || !out[0])
        return ej_jresult(env, -1, "missing archive or output path");

    archive_ctx *a = archive_open(path);
    if (!a) return ej_jresult(env, -1, "unrecognised or unreadable archive");
    int n = archive_count(a);
    int rc = archive_extract_all(a, out);
    archive_close(a);
    if (rc != 0) return ej_jresult(env, -1, "cannot create the output tree");

    char detail[64];
    if (n < 0) n = 0;
    snprintf(detail, sizeof(detail), "extracted %d entries", n);
    return ej_jresult(env, 0, detail);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_archiveCreate(JNIEnv *env, jobject thiz, jstring jdir,
                                              jstring jout, jboolean jgzip) {
    (void)thiz;
    char dir[4096], out[4096];
    if (jstr_copy(env, jdir, dir, sizeof(dir)) != 0)
        return ej_jresult(env, -1, "source path too long");
    if (jstr_copy(env, jout, out, sizeof(out)) != 0)
        return ej_jresult(env, -1, "output path too long");
    if (!dir[0] || !out[0])
        return ej_jresult(env, -1, "missing source or output path");

    int gzip = jgzip ? 1 : 0;
    if (tar_create(dir, out, gzip) != 0)
        return ej_jresult(env, -1, "cannot create the tar archive");
    char detail[64];
    snprintf(detail, sizeof(detail), "created %s (%llu bytes)",
             gzip ? "tar.gz" : "tar", file_size(out));
    return ej_jresult(env, 0, detail);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_gzipCompress(JNIEnv *env, jobject thiz, jstring jpath,
                                             jstring jout) {
    (void)thiz;
    char path[4096], out[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return ej_jresult(env, -1, "input path too long");
    if (jstr_copy(env, jout, out, sizeof(out)) != 0)
        return ej_jresult(env, -1, "output path too long");
    if (!path[0] || !out[0])
        return ej_jresult(env, -1, "missing input or output path");
    if (gzip_compress_file(path, out) != 0)
        return ej_jresult(env, -1, "cannot gzip the file");

    char detail[64];
    snprintf(detail, sizeof(detail), "wrote %llu bytes", file_size(out));
    return ej_jresult(env, 0, detail);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_gzipDecompress(JNIEnv *env, jobject thiz, jstring jpath,
                                               jstring jout, jlong jmax) {
    (void)thiz;
    char path[4096], out[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return ej_jresult(env, -1, "input path too long");
    if (jstr_copy(env, jout, out, sizeof(out)) != 0)
        return ej_jresult(env, -1, "output path too long");
    if (!path[0] || !out[0])
        return ej_jresult(env, -1, "missing input or output path");

    /* 0/default = 1 GiB; clamp 1 byte .. 4 GiB, and fit size_t (32-bit ABIs). */
    const uint64_t gib = 1024ull * 1024ull * 1024ull;
    uint64_t want = jmax > 0 ? (uint64_t)jmax : gib;
    if (want > 4 * gib) want = 4 * gib;
    if (want == 0) want = 1;
    size_t max_out = want > (uint64_t)SIZE_MAX ? SIZE_MAX : (size_t)want;

    if (gzip_decompress_file(path, out, max_out) != 0)
        return ej_jresult(env, -1, "invalid gzip or output over the limit");

    char detail[64];
    snprintf(detail, sizeof(detail), "wrote %llu bytes", file_size(out));
    return ej_jresult(env, 0, detail);
}
