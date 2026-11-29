/* DEX analysis: statistics, cross-references and semantic diff over a plain
 * .dex or an entry inside an APK.  Core results are already JSON; they are
 * returned as-is.  Failures use the metricsRead convention "-1\t<detail>". */
#include "ej_jni_util.h"
#include "dex_analysis.h"
#include "mmap_file.h"

#include <stdlib.h>
#include <string.h>

/* Input lifetime: either a read-only mapping (plain file) or a heap copy of a
 * zip entry.  `data` points into one of them and dies at dex_input_close().
 * dex_refs keeps borrowing `data` until dex_refs_close(), so close it first. */
typedef struct {
    ej_map map;
    uint8_t *entry;
    const uint8_t *data;
    size_t size;
} dex_input;

static int dex_input_open(const char *path, const char *entry, dex_input *in) {
    memset(in, 0, sizeof(*in));
    if (!path || !path[0]) return -1;
    if (entry && entry[0]) {
        in->entry = ej_read_zip_entry(path, entry, &in->size);
        if (!in->entry) return -1;
        in->data = in->entry;
        return 0;
    }
    /* Empty files map to data=NULL/size=0; the core rejects them. */
    if (ej_map_open(path, &in->map) < 0) return -1;
    in->data = in->map.data;
    in->size = in->map.size;
    return 0;
}

static void dex_input_close(dex_input *in) {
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

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_dexStats(JNIEnv *env, jobject thiz, jstring jpath,
                                         jstring jentry) {
    (void)thiz;
    char path[4096], entry[1024];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0 ||
        jstr_copy(env, jentry, entry, sizeof(entry)) != 0)
        return ej_jresult(env, -1, "path or entry too long");

    dex_input in;
    if (dex_input_open(path, entry, &in) != 0)
        return ej_jresult(env, -1, "unreadable dex");
    char *json = dex_stats_json(in.data, in.size);
    jstring out = json ? ej_jstr(env, json)
                       : ej_jresult(env, -1, "invalid or unsupported dex");
    free(json);
    dex_input_close(&in);
    return out;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_dexRefs(JNIEnv *env, jobject thiz, jstring jpath,
                                        jstring jentry, jstring jmode, jstring jquery,
                                        jint limit) {
    (void)thiz;
    char path[4096], entry[1024], mode[32], query[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0 ||
        jstr_copy(env, jentry, entry, sizeof(entry)) != 0 ||
        jstr_copy(env, jmode, mode, sizeof(mode)) != 0 ||
        jstr_copy(env, jquery, query, sizeof(query)) != 0)
        return ej_jresult(env, -1, "path, entry, mode or query too long");
    if (!query[0]) return ej_jresult(env, -1, "empty query");
    int mode_kind;
    if (strcmp(mode, "callers") == 0) mode_kind = 0;
    else if (strcmp(mode, "find") == 0) mode_kind = 1;
    else if (strcmp(mode, "callees") == 0) mode_kind = 2;
    else return ej_jresult(env, -1, "unknown mode (want callers|find|callees)");
    int cap = (int)limit;
    if (cap <= 0) cap = 100;
    if (cap > 1000) cap = 1000;

    dex_input in;
    if (dex_input_open(path, entry, &in) != 0)
        return ej_jresult(env, -1, "unreadable dex");
    dex_refs *r = dex_refs_open(in.data, in.size);
    if (!r) {
        dex_input_close(&in);
        return ej_jresult(env, -1, "invalid or unsupported dex");
    }

    char *json;
    if (mode_kind == 0)
        json = dex_refs_callers_json(r, query, cap);
    else if (mode_kind == 1)
        json = dex_refs_find_methods(r, query, cap);
    else
        json = dex_refs_callees_json(r, query, cap);

    jstring out = json ? ej_jstr(env, json)
                       : ej_jresult(env, -1, "dex refs query failed");
    free(json);
    dex_refs_close(r);
    dex_input_close(&in);
    return out;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_dexDiff(JNIEnv *env, jobject thiz, jstring jpath_a,
                                        jstring jentry_a, jstring jpath_b,
                                        jstring jentry_b) {
    (void)thiz;
    char path_a[4096], entry_a[1024], path_b[4096], entry_b[1024];
    if (jstr_copy(env, jpath_a, path_a, sizeof(path_a)) != 0 ||
        jstr_copy(env, jentry_a, entry_a, sizeof(entry_a)) != 0 ||
        jstr_copy(env, jpath_b, path_b, sizeof(path_b)) != 0 ||
        jstr_copy(env, jentry_b, entry_b, sizeof(entry_b)) != 0)
        return ej_jresult(env, -1, "path or entry too long");

    dex_input a, b;
    if (dex_input_open(path_a, entry_a, &a) != 0)
        return ej_jresult(env, -1, "unreadable first dex");
    if (dex_input_open(path_b, entry_b, &b) != 0) {
        dex_input_close(&a);
        return ej_jresult(env, -1, "unreadable second dex");
    }

    char *json = dex_diff_json(a.data, a.size, b.data, b.size);
    jstring out = json ? ej_jstr(env, json)
                       : ej_jresult(env, -1, "invalid or unsupported dex");
    free(json);
    dex_input_close(&b);
    dex_input_close(&a);
    return out;
}
