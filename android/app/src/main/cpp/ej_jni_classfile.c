/* DEX -> JAR bridge: expose the native classfile writer to the app. */
#include "ej_jni_util.h"
#include "classfile.h"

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
