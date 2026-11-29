/* File utilities bridge: hashes, batch rename, permissions/ownership,
 * duplicate and disk-usage reports, split and join.  The core returns JSON for
 * report calls; this file only parses arguments and frees the strings. */
#include "ej_jni_util.h"
#include "fileutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static jstring take_json(JNIEnv *env, fu_json *j) {
    char *s = fu_json_take(j);
    jstring out = ej_jstr(env, s ? s : "{\"status\":-1,\"error\":\"out of memory\"}");
    free(s);
    return out;
}

static jstring json_err(JNIEnv *env, const char *msg) {
    fu_json j;
    fu_json_init(&j);
    fu_json_add(&j, "{\"status\":-1,\"error\":");
    fu_json_str(&j, msg);
    fu_json_add(&j, "}");
    return take_json(env, &j);
}

static void jnum_ll(fu_json *j, long long v) {
    char tmp[24];
    int n = snprintf(tmp, sizeof(tmp), "%lld", v);
    if (n > 0) fu_json_add(j, tmp);
}

static int token_is(const char *s, size_t n, const char *lit) {
    return strlen(lit) == n && memcmp(s, lit, n) == 0;
}

/* "md5,sha1,sha256,crc32" (also +, | and spaces); empty or "all" = every
 * hash.  Returns 0 for an unknown token or no token at all. */
static unsigned hash_mask(const char *spec) {
    if (!spec[0]) return FU_HASH_ALL;
    unsigned mask = 0;
    const char *p = spec;
    while (*p) {
        while (*p == ',' || *p == '+' || *p == '|' || *p == ' ') p++;
        if (!*p) break;
        const char *t = p;
        while (*p && *p != ',' && *p != '+' && *p != '|' && *p != ' ') p++;
        size_t n = (size_t)(p - t);
        if (token_is(t, n, "all")) return FU_HASH_ALL;
        if (token_is(t, n, "md5")) mask |= FU_HASH_MD5;
        else if (token_is(t, n, "sha1")) mask |= FU_HASH_SHA1;
        else if (token_is(t, n, "sha256")) mask |= FU_HASH_SHA256;
        else if (token_is(t, n, "crc32")) mask |= FU_HASH_CRC32;
        else return 0;
    }
    return mask & FU_HASH_ALL;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_hashFile(JNIEnv *env, jobject thiz, jstring jpath,
                                         jstring jalgos) {
    (void)thiz;
    char path[4096], algos[128];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return ej_jresult(env, -1, "path too long");
    if (jstr_copy(env, jalgos, algos, sizeof(algos)) != 0)
        return ej_jresult(env, -1, "algorithm list too long");

    unsigned mask = hash_mask(algos);
    if (!mask) return ej_jresult(env, -1, "unknown hash algorithm");
    char text[FU_HASH_TEXT_MAX];
    if (hash_file(path, mask, text, sizeof(text)) != 0)
        return ej_jresult(env, -1, "cannot hash file");
    return ej_jstr(env, text);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_batchRename(JNIEnv *env, jobject thiz, jstring jdir,
                                            jstring jpattern, jstring jreplacement,
                                            jstring jprefix, jstring jsuffix, jint jstart,
                                            jboolean jdry, jboolean jrecursive) {
    (void)thiz;
    char dir[4096], pattern[1024], repl[1024], prefix[1024], suffix[1024];
    if (jstr_copy(env, jdir, dir, sizeof(dir)) != 0)
        return json_err(env, "dir too long");
    if (jstr_copy(env, jpattern, pattern, sizeof(pattern)) != 0 ||
        jstr_copy(env, jreplacement, repl, sizeof(repl)) != 0 ||
        jstr_copy(env, jprefix, prefix, sizeof(prefix)) != 0 ||
        jstr_copy(env, jsuffix, suffix, sizeof(suffix)) != 0)
        return json_err(env, "pattern, replacement, prefix or suffix too long");

    fu_rename_stats st;
    char *report = NULL;
    int rc = batch_rename(dir, pattern, repl, prefix, suffix, (int)jstart,
                          jdry ? 1 : 0, jrecursive ? 1 : 0, &st, &report);
    if (rc != 0 || !report) {
        free(report);
        return json_err(env, "cannot batch rename this directory");
    }
    jstring out = ej_jstr(env, report);
    free(report);
    return out;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_chmodPath(JNIEnv *env, jobject thiz, jstring jpath,
                                          jint jmode, jboolean jrecursive) {
    (void)thiz;
    char path[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return json_err(env, "path too long");
    unsigned mode = (unsigned)jmode & 07777u;
    int recursive = jrecursive ? 1 : 0;

    fu_perm_stats st;
    if (chmod_path(path, mode, recursive, &st) != 0)
        return json_err(env, "cannot chmod path");

    char mstr[16];
    snprintf(mstr, sizeof(mstr), "%04o", mode);
    fu_json j;
    fu_json_init(&j);
    fu_json_add(&j, "{\"status\":0,\"path\":"); fu_json_str(&j, path);
    fu_json_add(&j, ",\"mode\":\""); fu_json_add(&j, mstr);
    fu_json_add(&j, "\",\"recursive\":");
    fu_json_add(&j, recursive ? "true" : "false");
    fu_json_add(&j, ",\"changed\":"); fu_json_num(&j, st.changed);
    fu_json_add(&j, ",\"failed\":");  fu_json_num(&j, st.failed);
    fu_json_add(&j, ",\"skipped\":"); fu_json_num(&j, st.skipped);
    fu_json_add(&j, "}");
    return take_json(env, &j);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_chownPath(JNIEnv *env, jobject thiz, jstring jpath,
                                          jint juid, jint jgid, jboolean jrecursive) {
    (void)thiz;
    char path[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return json_err(env, "path too long");
    long uid = (long)juid, gid = (long)jgid;
    if (uid < -1 || gid < -1)
        return json_err(env, "uid and gid must be -1 or a non-negative id");
    int recursive = jrecursive ? 1 : 0;

    fu_perm_stats st;
    if (chown_path(path, uid, gid, recursive, &st) != 0)
        return json_err(env, "cannot chown path");

    fu_json j;
    fu_json_init(&j);
    fu_json_add(&j, "{\"status\":0,\"path\":"); fu_json_str(&j, path);
    fu_json_add(&j, ",\"uid\":"); jnum_ll(&j, uid);
    fu_json_add(&j, ",\"gid\":"); jnum_ll(&j, gid);
    fu_json_add(&j, ",\"recursive\":");
    fu_json_add(&j, recursive ? "true" : "false");
    fu_json_add(&j, ",\"changed\":"); fu_json_num(&j, st.changed);
    fu_json_add(&j, ",\"failed\":");  fu_json_num(&j, st.failed);
    fu_json_add(&j, ",\"skipped\":"); fu_json_num(&j, st.skipped);
    fu_json_add(&j, "}");
    return take_json(env, &j);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_findDuplicates(JNIEnv *env, jobject thiz, jstring jroot,
                                               jlong jmin, jint jmax) {
    (void)thiz;
    char root[4096];
    if (jstr_copy(env, jroot, root, sizeof(root)) != 0)
        return json_err(env, "root too long");
    uint64_t min_size = jmin > 0 ? (uint64_t)jmin : 0;
    size_t max_files = jmax > 0 ? (size_t)jmax : 0;

    char *report = NULL;
    int rc = find_duplicates(root, min_size, max_files, &report);
    if (!report) return json_err(env, rc != 0 ? "duplicate scan failed" : "out of memory");
    jstring out = ej_jstr(env, report);
    free(report);
    return out;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_diskUsage(JNIEnv *env, jobject thiz, jstring jroot,
                                          jint jdepth, jint jlimit) {
    (void)thiz;
    char root[4096];
    if (jstr_copy(env, jroot, root, sizeof(root)) != 0)
        return json_err(env, "root too long");
    int depth = jdepth < 0 ? 0 : jdepth > 64 ? 64 : (int)jdepth;
    int limit = jlimit < 1 ? 20 : jlimit > 1000 ? 1000 : (int)jlimit;

    char *report = NULL;
    int rc = disk_usage(root, depth, limit, &report);
    if (!report) return json_err(env, rc != 0 ? "disk usage failed" : "out of memory");
    jstring out = ej_jstr(env, report);
    free(report);
    return out;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_splitFile(JNIEnv *env, jobject thiz, jstring jpath,
                                          jstring jprefix, jlong jchunk) {
    (void)thiz;
    char path[4096], prefix[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return json_err(env, "path too long");
    if (jstr_copy(env, jprefix, prefix, sizeof(prefix)) != 0)
        return json_err(env, "output prefix too long");
    if (jchunk <= 0) return json_err(env, "chunk_size must be positive");

    unsigned parts = 0;
    uint64_t bytes = 0;
    char err[256];
    if (split_file(path, prefix, (uint64_t)jchunk, &parts, &bytes, err, sizeof(err)) != 0)
        return json_err(env, err[0] ? err : "split failed");

    fu_json j;
    fu_json_init(&j);
    fu_json_add(&j, "{\"status\":0,\"path\":"); fu_json_str(&j, path);
    fu_json_add(&j, ",\"out_prefix\":"); fu_json_str(&j, prefix);
    fu_json_add(&j, ",\"chunk_size\":"); fu_json_num(&j, (uint64_t)jchunk);
    fu_json_add(&j, ",\"parts\":"); fu_json_num(&j, parts);
    fu_json_add(&j, ",\"bytes\":"); fu_json_num(&j, bytes);
    fu_json_add(&j, "}");
    return take_json(env, &j);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_joinFile(JNIEnv *env, jobject thiz, jstring jprefix,
                                         jstring jout, jint jparts) {
    (void)thiz;
    char prefix[4096], out_path[4096];
    if (jstr_copy(env, jprefix, prefix, sizeof(prefix)) != 0)
        return json_err(env, "prefix too long");
    if (jstr_copy(env, jout, out_path, sizeof(out_path)) != 0)
        return json_err(env, "output path too long");
    if (jparts < 1 || jparts > 100000)
        return json_err(env, "parts must be 1..100000");

    uint64_t bytes = 0;
    char err[256];
    if (join_file(prefix, out_path, (unsigned)jparts, &bytes, err, sizeof(err)) != 0)
        return json_err(env, err[0] ? err : "join failed");

    fu_json j;
    fu_json_init(&j);
    fu_json_add(&j, "{\"status\":0,\"prefix\":"); fu_json_str(&j, prefix);
    fu_json_add(&j, ",\"out\":"); fu_json_str(&j, out_path);
    fu_json_add(&j, ",\"parts\":"); fu_json_num(&j, (uint64_t)jparts);
    fu_json_add(&j, ",\"bytes\":"); fu_json_num(&j, bytes);
    fu_json_add(&j, "}");
    return take_json(env, &j);
}
