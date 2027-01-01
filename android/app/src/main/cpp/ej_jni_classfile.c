/* DEX -> JAR bridge: expose the native classfile writer to the app. */
#include "ej_jni_util.h"
#include "classfile.h"
#include "decompile.h"

#include <stdio.h>

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_dexToJar(JNIEnv *env, jobject thiz, jstring jinput, jstring jout) {
    (void)thiz;
    const char *in = (*env)->GetStringUTFChars(env, jinput, NULL);
    const char *out = (*env)->GetStringUTFChars(env, jout, NULL);
    jstring res;
    if (!in || !out) {
        res = ej_jresult(env, -1, "bad paths");
    } else {
        int rc = dex_to_jar(in, out);
        const char *detail = rc == 0 ? "JAR written" : cf_last_error();
        res = ej_jresult(env, rc == 0 ? 0 : -1, detail && detail[0] ? detail : "dex_to_jar failed");
    }
    if (in) (*env)->ReleaseStringUTFChars(env, jinput, in);
    if (out) (*env)->ReleaseStringUTFChars(env, jout, out);
    return res;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_jarToDex(JNIEnv *env, jobject thiz, jstring jinput, jstring jout) {
    (void)thiz;
    const char *in = (*env)->GetStringUTFChars(env, jinput, NULL);
    const char *out = (*env)->GetStringUTFChars(env, jout, NULL);
    jstring res;
    if (!in || !out) {
        res = ej_jresult(env, -1, "bad paths");
    } else {
        char report[128] = "";
        int rc = jar_to_dex(in, out, report, sizeof(report));
        const char *detail = rc == 0
            ? (report[0] ? report : "DEX written")
            : cf_last_error();
        res = ej_jresult(env, rc == 0 ? 0 : -1, detail && detail[0] ? detail : "jar_to_dex failed");
    }
    if (in) (*env)->ReleaseStringUTFChars(env, jinput, in);
    if (out) (*env)->ReleaseStringUTFChars(env, jout, out);
    return res;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_decompileJava(JNIEnv *env, jobject thiz, jstring jinput, jstring jout) {
    (void)thiz;
    const char *in = (*env)->GetStringUTFChars(env, jinput, NULL);
    const char *out = (*env)->GetStringUTFChars(env, jout, NULL);
    jstring res;
    if (!in || !out) {
        res = ej_jresult(env, -1, "bad paths");
    } else {
        char report[192] = "";
        int rc = decompile_dex(in, out, report, sizeof(report));
        const char *detail = rc == 0
            ? (report[0] ? report : "Java sources written")
            : dc_last_error();
        res = ej_jresult(env, rc == 0 ? 0 : -1, detail && detail[0] ? detail : "decompile_dex failed");
    }
    if (in) (*env)->ReleaseStringUTFChars(env, jinput, in);
    if (out) (*env)->ReleaseStringUTFChars(env, jout, out);
    return res;
}
