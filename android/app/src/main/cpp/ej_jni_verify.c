/* APK verification: one-line JSON verdict for the analysis screen.
 *
 * Contract: on fatal I/O this returns "-1\tunreadable apk" (ej_jresult), the
 * same "rc<TAB>detail" shape as metricsRead.  A readable APK is always
 * {"rc":0,...} even when individual scheme verdicts are 0 (failed) or -1
 * (absent); the screen reads the fields, not rc. */
#include "ej_jni_util.h"
#include "apk_verify.h"

#include <stdio.h>
#include <string.h>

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

/* Escape a core string for a JSON literal: quote, backslash and C0 controls
 * (as \u00XX).  Bytes >= 0x20 (including UTF-8) are copied untouched.  Always
 * NUL-terminates; returns the bytes written, truncated to cap - 1. */
static size_t json_esc(char *dst, size_t cap, const char *src) {
    size_t o = 0;
    if (!cap) return 0;
    for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p; p++) {
        char tmp[7];
        const char *rep;
        size_t n;
        if (*p == '"') {
            rep = "\\\"";
            n = 2;
        } else if (*p == '\\') {
            rep = "\\\\";
            n = 2;
        } else if (*p < 0x20) {
            snprintf(tmp, sizeof(tmp), "\\u%04x", (unsigned)*p);
            rep = tmp;
            n = 6;
        } else {
            tmp[0] = (char)*p;
            tmp[1] = '\0';
            rep = tmp;
            n = 1;
        }
        if (o + n >= cap) break;
        memcpy(dst + o, rep, n);
        o += n;
    }
    dst[o] = '\0';
    return o;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_verifyApk(JNIEnv *env, jobject thiz, jstring jpath) {
    (void)thiz;
    char path[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0)
        return ej_jresult(env, -1, "path too long");
    if (!path[0]) return ej_jresult(env, -1, "empty path");

    apk_verify_result r;
    if (apk_verify_file(path, &r) != 0)
        return ej_jresult(env, -1, "unreadable apk");

    /* The core always NUL-terminates these, but a fixed-size field is cheap to
     * pin defensively.  Worst-case escaped sizes: 64*6, 255*6, 159*6. */
    r.cert_sha256[sizeof(r.cert_sha256) - 1] = '\0';
    r.cert_subject[sizeof(r.cert_subject) - 1] = '\0';
    r.error[sizeof(r.error) - 1] = '\0';
    char sha[512], subject[1792], error[1024], json[4096];
    json_esc(sha, sizeof(sha), r.cert_sha256);
    json_esc(subject, sizeof(subject), r.cert_subject);
    json_esc(error, sizeof(error), r.error);

    int n = snprintf(json, sizeof(json),
                     "{\"rc\":0,\"v1\":%d,\"v2\":%d,\"v3\":%d,\"v31\":%d,"
                     "\"zip_ok\":%d,\"cert_count\":%d,\"cert_sha256\":\"%s\","
                     "\"cert_subject\":\"%s\",\"min_sdk\":%d,\"max_sdk\":%d,"
                     "\"error\":\"%s\"}",
                     r.v1, r.v2, r.v3, r.v31, r.zip_ok, r.cert_count,
                     sha, subject, r.min_sdk, r.max_sdk, error);
    if (n < 0 || (size_t)n >= sizeof(json))
        return ej_jresult(env, -1, "verify result too large");
    return ej_jstr(env, json);
}
