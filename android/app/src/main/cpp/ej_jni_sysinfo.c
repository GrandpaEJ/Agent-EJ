/* System-wide /proc snapshot: memory, load and cumulative CPU times. */
#include "ej_jni_util.h"
#include "sysinfo.h"

#include <stdio.h>
#include <string.h>

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_sysinfoRead(JNIEnv *env, jobject thiz) {
    (void)thiz;
    ej_sysinfo si;
    ej_cpu_times cpu;
    char buf[640];

    int mem_ok = sysinfo_read(&si);
    int cpu_ok = sysinfo_cpu_read(&cpu);
    if (mem_ok != 0 && cpu_ok != 0)
        return ej_jresult(env, -1, "sysinfo unavailable");
    int n = sysinfo_format_json(&si, &cpu, buf, sizeof(buf));
    if (n < 0 || (size_t)n >= sizeof(buf))
        return ej_jresult(env, -1, "sysinfo formatting failed");
    return ej_jstr(env, buf);
}
