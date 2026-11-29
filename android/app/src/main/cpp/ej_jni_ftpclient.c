/* FTP client bridge.  A Kotlin handle is the raw ftp_client pointer; every
 * call can block (DNS, control and data I/O, 30 s socket timeouts), so the
 * screen runs them on a worker dispatcher.  One handle is single-threaded:
 * the Kotlin session serializes use and close.
 *
 * ftp_list() yields "name<TAB>size<TAB>kind"; the frozen Kotlin contract is
 * "type<TAB>size<TAB>name", so row_to_contract() rewrites each row in place
 * (the byte count is identical) and no second row array is allocated.
 *
 * ftpConnect has no detail channel: 0 means the host was unreachable, the
 * port was closed or the login was rejected.  Every later operation reports
 * the native detail as "rc<TAB>text".
 */
#include "ej_jni_util.h"
#include "ftp_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FTPC_JNI_PATH 4096

static ftp_client *handle_of(jlong h) {
    return (ftp_client *)(intptr_t)h;
}

/* Copy a nullable JNI string into a stack buffer (NULL -> "").  Returns 0 on
 * success, -1 when the VM cannot give UTF chars, the value does not fit or an
 * exception is pending. */
static int jstr_copy(JNIEnv *env, jstring js, char *buf, size_t cap) {
    const char *s;
    size_t n;
    buf[0] = '\0';
    if (!js) return 0;
    s = (*env)->GetStringUTFChars(env, js, NULL);
    if (!s) return -1;
    n = strlen(s);
    if (n >= cap) {
        (*env)->ReleaseStringUTFChars(env, js, s);
        return -1;
    }
    memcpy(buf, s, n + 1);
    (*env)->ReleaseStringUTFChars(env, js, s);
    return 0;
}

/* A too-long argument is our error; a pending VM exception must win. */
static jstring arg_error(JNIEnv *env, const char *what) {
    if ((*env)->ExceptionCheck(env)) return NULL;
    return ej_jresult(env, -1, what);
}

/* Throw through a Java String so arbitrary server bytes (not necessarily
 * modified UTF-8) are sanitized by ej_jstr instead of NewStringUTF. */
static void throw_named(JNIEnv *env, const char *cls_name, const char *msg) {
    jclass cls = (*env)->FindClass(env, cls_name);
    jmethodID ctor;
    jstring s;
    jobject ex;
    if (!cls) return;
    ctor = (*env)->GetMethodID(env, cls, "<init>", "(Ljava/lang/String;)V");
    if (!ctor) return;
    s = ej_jstr(env, msg && *msg ? msg : "FTP client error");
    if (!s) return;
    ex = (*env)->NewObject(env, cls, ctor, s);
    if (ex) (*env)->Throw(env, (jthrowable)ex);
}

static void free_names(char **items, int n) {
    int i;
    if (!items) return;
    for (i = 0; i < n; i++) free(items[i]);
    free(items);
}

/* "name\tsize\tkind" -> "kind\tsize\tname" in the same bytes.  The native
 * side always emits three fields; the fallback keeps a malformed row visible. */
static int row_to_contract(char *row) {
    char out[FTPC_JNI_PATH];
    const char *t1 = strchr(row, '\t');
    const char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
    size_t nlen, slen, o = 0;
    char kind;

    if (!t1 || !t2) {
        int n = snprintf(out, sizeof out, "f\t-1\t%s", row);
        if (n < 0 || (size_t)n >= sizeof out) return -1;
        memcpy(row, out, (size_t)n + 1);
        return 0;
    }
    nlen = (size_t)(t1 - row);
    slen = (size_t)(t2 - (t1 + 1));
    kind = (t2[1] == 'd' || t2[1] == 'l' || t2[1] == 'f') ? t2[1] : 'f';
    if (1 + 1 + slen + 1 + nlen + 1 > sizeof out) return -1;
    out[o++] = kind;
    out[o++] = '\t';
    memcpy(out + o, t1 + 1, slen);
    o += slen;
    out[o++] = '\t';
    memcpy(out + o, row, nlen);
    o += nlen;
    out[o] = '\0';
    memcpy(row, out, o + 1);
    return 0;
}

JNIEXPORT jlong JNICALL
Java_org_agentej_android_Native_ftpConnect(JNIEnv *env, jobject thiz, jstring jhost,
                                           jint jport, jstring juser, jstring jpass) {
    char host[256], user[512], pass[512], err[256];
    int port;
    (void)thiz;

    if (jstr_copy(env, jhost, host, sizeof host) != 0 ||
        jstr_copy(env, juser, user, sizeof user) != 0 ||
        jstr_copy(env, jpass, pass, sizeof pass) != 0)
        return 0;
    port = (jport >= 1 && jport <= 65535) ? (int)jport : 21;
    return (jlong)(intptr_t)ftp_connect(host, port, user[0] ? user : NULL,
                                        pass[0] ? pass : NULL, err, sizeof err);
}

JNIEXPORT void JNICALL
Java_org_agentej_android_Native_ftpClose(JNIEnv *env, jobject thiz, jlong jh) {
    (void)env;
    (void)thiz;
    ftp_close(handle_of(jh));
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpPwd(JNIEnv *env, jobject thiz, jlong jh) {
    ftp_client *c = handle_of(jh);
    char path[FTPC_JNI_PATH];
    (void)thiz;

    if (!c) return ej_jresult(env, -1, "not connected");
    if (ftp_pwd(c, path, sizeof path) != 0)
        return ej_jresult(env, -1, ftp_error(c));
    return ej_jstr(env, path);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpCwd(JNIEnv *env, jobject thiz, jlong jh,
                                       jstring jdir) {
    ftp_client *c = handle_of(jh);
    char dir[FTPC_JNI_PATH];
    (void)thiz;

    if (!c) return ej_jresult(env, -1, "not connected");
    if (jstr_copy(env, jdir, dir, sizeof dir) != 0)
        return arg_error(env, "directory path is too long");
    if (ftp_cwd(c, dir) != 0) return ej_jresult(env, -1, ftp_error(c));
    return ej_jresult(env, 0, "changed directory");
}

JNIEXPORT jobjectArray JNICALL
Java_org_agentej_android_Native_ftpList(JNIEnv *env, jobject thiz, jlong jh,
                                        jstring jdir) {
    ftp_client *c = handle_of(jh);
    char dir[FTPC_JNI_PATH];
    char **names = NULL;
    jobjectArray out;
    int count = 0, i;
    (void)thiz;

    if (!c) {
        throw_named(env, "java/lang/IllegalStateException", "not connected");
        return NULL;
    }
    if (jstr_copy(env, jdir, dir, sizeof dir) != 0) {
        if (!(*env)->ExceptionCheck(env))
            throw_named(env, "java/lang/IllegalStateException",
                        "directory path is too long");
        return NULL;
    }
    if (ftp_list(c, dir, &names, &count) != 0) {
        throw_named(env, "java/lang/IllegalStateException", ftp_error(c));
        return NULL;
    }
    for (i = 0; i < count; i++) {
        if (row_to_contract(names[i]) != 0) {
            free_names(names, count);
            throw_named(env, "java/lang/IllegalStateException",
                        "malformed listing row");
            return NULL;
        }
    }
    out = ej_jstr_array(env, (const char **)names, count);
    free_names(names, count);
    return out;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpDownload(JNIEnv *env, jobject thiz, jlong jh,
                                            jstring jremote, jstring jlocal) {
    ftp_client *c = handle_of(jh);
    char remote[FTPC_JNI_PATH], local[FTPC_JNI_PATH];
    (void)thiz;

    if (!c) return ej_jresult(env, -1, "not connected");
    if (jstr_copy(env, jremote, remote, sizeof remote) != 0)
        return arg_error(env, "remote path is too long");
    if (jstr_copy(env, jlocal, local, sizeof local) != 0)
        return arg_error(env, "local path is too long");
    if (ftp_download(c, remote, local) != 0)
        return ej_jresult(env, -1, ftp_error(c));
    return ej_jresult(env, 0, "downloaded");
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpUpload(JNIEnv *env, jobject thiz, jlong jh,
                                          jstring jlocal, jstring jremote) {
    ftp_client *c = handle_of(jh);
    char local[FTPC_JNI_PATH], remote[FTPC_JNI_PATH];
    (void)thiz;

    if (!c) return ej_jresult(env, -1, "not connected");
    if (jstr_copy(env, jlocal, local, sizeof local) != 0)
        return arg_error(env, "local path is too long");
    if (jstr_copy(env, jremote, remote, sizeof remote) != 0)
        return arg_error(env, "remote path is too long");
    if (ftp_upload(c, local, remote) != 0)
        return ej_jresult(env, -1, ftp_error(c));
    return ej_jresult(env, 0, "uploaded");
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpDelete(JNIEnv *env, jobject thiz, jlong jh,
                                          jstring jremote) {
    ftp_client *c = handle_of(jh);
    char remote[FTPC_JNI_PATH];
    (void)thiz;

    if (!c) return ej_jresult(env, -1, "not connected");
    if (jstr_copy(env, jremote, remote, sizeof remote) != 0)
        return arg_error(env, "remote path is too long");
    if (ftp_delete(c, remote) != 0) return ej_jresult(env, -1, ftp_error(c));
    return ej_jresult(env, 0, "deleted");
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpRename(JNIEnv *env, jobject thiz, jlong jh,
                                          jstring jfrom, jstring jto) {
    ftp_client *c = handle_of(jh);
    char from[FTPC_JNI_PATH], to[FTPC_JNI_PATH];
    (void)thiz;

    if (!c) return ej_jresult(env, -1, "not connected");
    if (jstr_copy(env, jfrom, from, sizeof from) != 0)
        return arg_error(env, "source path is too long");
    if (jstr_copy(env, jto, to, sizeof to) != 0)
        return arg_error(env, "target path is too long");
    if (ftp_rename(c, from, to) != 0) return ej_jresult(env, -1, ftp_error(c));
    return ej_jresult(env, 0, "renamed");
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpMkdir(JNIEnv *env, jobject thiz, jlong jh,
                                         jstring jdir) {
    ftp_client *c = handle_of(jh);
    char dir[FTPC_JNI_PATH];
    (void)thiz;

    if (!c) return ej_jresult(env, -1, "not connected");
    if (jstr_copy(env, jdir, dir, sizeof dir) != 0)
        return arg_error(env, "directory path is too long");
    if (ftp_mkdir(c, dir) != 0) return ej_jresult(env, -1, ftp_error(c));
    return ej_jresult(env, 0, "created directory");
}
