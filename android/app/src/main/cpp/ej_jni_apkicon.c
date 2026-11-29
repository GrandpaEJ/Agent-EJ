/* APK launcher icon bridge: list candidate raster icon entries and replace
 * them with a PNG/WebP, optionally signing the result. */
#include "ej_jni_util.h"
#include "apk_icon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define APK_ICON_MAX 64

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

/* C0 controls would forge extra columns in a list row; UTF-8 passes through. */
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

JNIEXPORT jobjectArray JNICALL
Java_org_agentej_android_Native_apkIconList(JNIEnv *env, jobject thiz, jstring jpath) {
    (void)thiz;
    char path[4096];
    if (jstr_copy(env, jpath, path, sizeof(path)) != 0) return NULL;

    apk_icon_entry entries[APK_ICON_MAX];
    int n = apk_icon_list(path, entries, APK_ICON_MAX);
    if (n < 0) return NULL;
    if (n > APK_ICON_MAX) n = APK_ICON_MAX;

    const char **items = (const char **)calloc((size_t)n + 1, sizeof(char *));
    int kept = 0;
    for (int i = 0; items && i < n; i++) {
        size_t need = strlen(entries[i].entry) + strlen(entries[i].config) + 16;
        char *line = (char *)malloc(need);
        if (!line) break;
        size_t at = copy_clean(line, need, entries[i].entry);
        line[at++] = '\t';
        at += copy_clean(line + at, need - at, entries[i].config);
        snprintf(line + at, need - at, "\t%d", entries[i].is_icon ? 1 : 0);
        items[kept++] = line;
    }

    jobjectArray arr = items ? ej_jstr_array(env, items, kept) : NULL;
    for (int i = 0; i < kept; i++) free((void *)items[i]);
    free(items);
    return arr;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_apkIconReplace(JNIEnv *env, jobject thiz, jstring japk,
                                               jstring jpng, jstring jentry, jstring jout,
                                               jstring jkey, jstring jcert) {
    (void)thiz;
    char apk[4096], png[4096], entry[512], out[4096], key[4096], cert[4096];
    if (jstr_copy(env, japk, apk, sizeof(apk)) != 0)
        return ej_jresult(env, -1, "APK path too long");
    if (jstr_copy(env, jpng, png, sizeof(png)) != 0)
        return ej_jresult(env, -1, "image path too long");
    if (jstr_copy(env, jentry, entry, sizeof(entry)) != 0)
        return ej_jresult(env, -1, "icon entry too long");
    if (jstr_copy(env, jout, out, sizeof(out)) != 0)
        return ej_jresult(env, -1, "output path too long");
    if (jstr_copy(env, jkey, key, sizeof(key)) != 0)
        return ej_jresult(env, -1, "key path too long");
    if (jstr_copy(env, jcert, cert, sizeof(cert)) != 0)
        return ej_jresult(env, -1, "certificate path too long");
    if (!apk[0] || !png[0] || !out[0])
        return ej_jresult(env, -1, "missing APK, image or output path");

    int replaced = 0;
    int rc = apk_icon_replace(apk, png, entry[0] ? entry : NULL, out,
                              key[0] ? key : NULL, cert[0] ? cert : NULL, &replaced);
    if (rc != 0) {
        const char *msg = rc == APK_ICON_ERR_NO_ICON
            ? "no replaceable raster launcher icon (adaptive XML is unsupported)"
            : rc == APK_ICON_ERR_IMAGE
            ? "input is not PNG/WebP or the entry is not a raster icon"
            : rc == APK_ICON_ERR_SIGN
            ? "APK signing failed"
            : "cannot read the APK/image or write the output APK";
        return ej_jresult(env, -1, msg);
    }

    char detail[32];
    snprintf(detail, sizeof(detail), "replaced=%d", replaced);
    return ej_jresult(env, 0, detail);
}
