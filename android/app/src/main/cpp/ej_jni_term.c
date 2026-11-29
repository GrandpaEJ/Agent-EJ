/* PTY terminal bridge: interactive sessions (raw byte I/O) and a one-shot
 * command runner.  Handles are opaque term_session pointers; 0 means failure
 * and every other entry point rejects 0 before touching the engine. */
#include "ej_jni_util.h"
#include "term.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TERM_READ_BUF 4096
#define TERM_JSON_MAX (4u * 1024u * 1024u)
/* Longer shell paths are truncated; a bad path then fails in the child and the
 * UI sees EOF, which is the same honest failure as a missing binary. */
#define TERM_SHELL_MAX 256

static int clamp_int(int v, int lo, int hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

static const char *shell_path(void) {
    return access("/system/bin/sh", X_OK) == 0 ? "/system/bin/sh" : "/bin/sh";
}

/* 0 is the invalid handle; the value came from a term_session pointer. */
static term_session *session_from(jlong handle) {
    return handle ? (term_session *)(intptr_t)handle : NULL;
}

/* Byte-array helper (ej_jni_util has no jbyteArray builder). */
static jbyteArray new_bytes(JNIEnv *env, const void *data, size_t len) {
    jbyteArray arr = (*env)->NewByteArray(env, (jsize)len);
    if (!arr) return NULL;
    if (len)
        (*env)->SetByteArrayRegion(env, arr, 0, (jsize)len, (const jbyte *)data);
    return arr;
}

/* Shared by termOpen (default shell) and termOpenShell (explicit shell).
 * jshell NULL selects /system/bin/sh (or /bin/sh); an empty string is rejected
 * so callers cannot silently fall back to $SHELL. */
static jlong term_open_common(JNIEnv *env, jstring jshell, jstring jcmd,
                              jint jcols, jint jrows) {
    char shellbuf[TERM_SHELL_MAX];
    const char *shell = shell_path();
    const char *cmd = NULL;

    if (jshell) {
        const char *s = (*env)->GetStringUTFChars(env, jshell, NULL);
        if (!s) return 0;
        jsize len = (*env)->GetStringUTFLength(env, jshell);
        if (len <= 0) {
            (*env)->ReleaseStringUTFChars(env, jshell, s);
            return 0;
        }
        size_t n = (size_t)len;
        if (n >= sizeof(shellbuf)) n = sizeof(shellbuf) - 1;
        memcpy(shellbuf, s, n);
        shellbuf[n] = '\0';
        (*env)->ReleaseStringUTFChars(env, jshell, s);
        if (shellbuf[0] == '\0') return 0;
        shell = shellbuf;
    }
    if (jcmd) {
        cmd = (*env)->GetStringUTFChars(env, jcmd, NULL);
        if (!cmd) return 0;
    }
    int cols = clamp_int((int)jcols, 20, 300);
    int rows = clamp_int((int)jrows, 5, 200);
    term_session *t = term_open(shell, cmd, cols, rows);
    /* The child owns a COW copy after fork, so the parent can release now. */
    if (cmd) (*env)->ReleaseStringUTFChars(env, jcmd, cmd);
    return (jlong)(intptr_t)t;
}

JNIEXPORT jlong JNICALL
Java_org_agentej_android_Native_termOpen(JNIEnv *env, jobject thiz, jstring jcmd,
                                         jint jcols, jint jrows) {
    (void)thiz;
    return term_open_common(env, NULL, jcmd, jcols, jrows);
}

JNIEXPORT jlong JNICALL
Java_org_agentej_android_Native_termOpenShell(JNIEnv *env, jobject thiz,
                                              jstring jshell, jstring jcmd,
                                              jint jcols, jint jrows) {
    (void)thiz;
    return term_open_common(env, jshell, jcmd, jcols, jrows);
}

JNIEXPORT jint JNICALL
Java_org_agentej_android_Native_termWrite(JNIEnv *env, jobject thiz, jlong handle,
                                          jstring jdata) {
    (void)thiz;
    term_session *t = session_from(handle);
    if (!t || !jdata) return -1;
    const char *s = (*env)->GetStringUTFChars(env, jdata, NULL);
    if (!s) return -1;
    jsize len = (*env)->GetStringUTFLength(env, jdata);
    int wrote = term_write(t, s, (size_t)len);
    (*env)->ReleaseStringUTFChars(env, jdata, s);
    return (jint)wrote;
}

JNIEXPORT jbyteArray JNICALL
Java_org_agentej_android_Native_termRead(JNIEnv *env, jobject thiz, jlong handle,
                                         jint jtimeout) {
    (void)thiz;
    term_session *t = session_from(handle);
    if (!t) return NULL;
    int timeout = clamp_int((int)jtimeout, 0, 5000);
    unsigned char buf[TERM_READ_BUF];
    int n = term_read(t, buf, sizeof(buf), timeout);
    if (n == -2) return new_bytes(env, NULL, 0);  /* timeout: empty array */
    if (n <= 0) return NULL;                     /* EOF or error */
    return new_bytes(env, buf, (size_t)n);
}

JNIEXPORT jint JNICALL
Java_org_agentej_android_Native_termResize(JNIEnv *env, jobject thiz, jlong handle,
                                           jint jcols, jint jrows) {
    (void)env;
    (void)thiz;
    term_session *t = session_from(handle);
    if (!t) return -1;
    return (jint)term_resize(t, clamp_int((int)jcols, 20, 300),
                             clamp_int((int)jrows, 5, 200));
}

JNIEXPORT void JNICALL
Java_org_agentej_android_Native_termClose(JNIEnv *env, jobject thiz, jlong handle) {
    (void)env;
    (void)thiz;
    term_close(session_from(handle));  /* term_close(NULL) is a no-op */
}

static size_t esc_width(unsigned char c) {
    if (c == '"' || c == '\\' || c == '\b' || c == '\f' || c == '\n' ||
        c == '\r' || c == '\t') return 2;
    return c < 0x20 ? 6 : 1;
}

/* JSON-escape src into dst; dst must hold esc_width() bytes per input byte. */
static size_t esc_into(char *dst, const unsigned char *src, size_t len) {
    static const char hex[] = "0123456789abcdef";
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = src[i];
        switch (c) {
        case '"': case '\\':
            dst[o++] = '\\'; dst[o++] = (char)c; break;
        case '\b': dst[o++] = '\\'; dst[o++] = 'b'; break;
        case '\f': dst[o++] = '\\'; dst[o++] = 'f'; break;
        case '\n': dst[o++] = '\\'; dst[o++] = 'n'; break;
        case '\r': dst[o++] = '\\'; dst[o++] = 'r'; break;
        case '\t': dst[o++] = '\\'; dst[o++] = 't'; break;
        default:
            if (c < 0x20) {
                dst[o++] = '\\'; dst[o++] = 'u'; dst[o++] = '0'; dst[o++] = '0';
                dst[o++] = hex[c >> 4]; dst[o++] = hex[c & 0x0f];
            } else {
                dst[o++] = (char)c;
            }
        }
    }
    return o;
}

static jstring exec_fail(JNIEnv *env) {
    return ej_jstr(env, "{\"status\":1,\"exit_code\":-1,\"output\":\"\"}");
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_termExec(JNIEnv *env, jobject thiz, jstring jcmd,
                                         jint jtimeout) {
    (void)thiz;
    if (!jcmd) return exec_fail(env);
    const char *cmd = (*env)->GetStringUTFChars(env, jcmd, NULL);
    if (!cmd) return exec_fail(env);

    int timeout = clamp_int((int)jtimeout, 1, 120000);
    char *out = NULL;
    size_t len = 0;
    int code = -1;
    int rc = term_exec(cmd, timeout, &out, &len, &code);
    (*env)->ReleaseStringUTFChars(env, jcmd, cmd);
    if (rc == 1 || !out) {
        free(out);
        return exec_fail(env);
    }

    /* Escape only what fits the JSON budget; the tail is replaced by a note. */
    size_t used = 0, esc = 0;
    for (size_t i = 0; i < len; i++) {
        size_t w = esc_width((unsigned char)out[i]);
        if (esc + w > TERM_JSON_MAX) break;
        esc += w;
        used = i + 1;
    }
    int cut = used < len;
    static const char note[] = "\\n[output truncated]";
    size_t cap = 96 + esc + (cut ? sizeof(note) - 1 : 0);
    char *json = malloc(cap);
    if (!json) {
        free(out);
        return exec_fail(env);
    }

    int p = snprintf(json, cap, "{\"status\":0,\"exit_code\":%d,\"output\":\"", code);
    size_t o = (p > 0 && (size_t)p < cap) ? (size_t)p : 0;
    o += esc_into(json + o, (const unsigned char *)out, used);
    if (cut) {
        memcpy(json + o, note, sizeof(note) - 1);
        o += sizeof(note) - 1;
    }
    json[o++] = '"';
    json[o++] = '}';
    json[o] = '\0';

    jstring res = ej_jstr(env, json);
    free(json);
    free(out);
    return res;
}
