/* Process metrics: one-line JSON snapshot for the diagnostics screen. */
#include "ej_jni_util.h"
#include "metrics.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_metricsRead(JNIEnv *env, jobject thiz) {
    (void)thiz;
    ej_metrics m;
    char buf[512];

    if (ej_metrics_read(&m) != 0)
        return ej_jresult(env, -1, "metrics unavailable");
    int n = ej_metrics_format_json(&m, buf, sizeof(buf));
    if (n < 0 || (size_t)n >= sizeof(buf))
        return ej_jresult(env, -1, "metrics unavailable");
    return ej_jstr(env, buf);
}
