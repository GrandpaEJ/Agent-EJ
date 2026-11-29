/*
 * tool_sysinfo.c — device-wide CPU/RAM/load snapshot for the agent.
 *
 * Wraps the allocation-free sysinfo core module: memory/swap/load/uptime come
 * from sysinfo_read(), the aggregate CPU percentages are measured over an
 * optional nanosleep() interval, and per-core percentages are sampled through
 * sysinfo_cpu_read_core() only when the caller asks for them.
 *
 * All scratch state lives on the stack; the only allocations are the returned
 * cJSON string and (rarely) a retry buffer when the formatted snapshot would
 * not fit the default stack buffer.
 */

#define _POSIX_C_SOURCE 200809L

#include "sysinfo.h"
#include "cJSON.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SYSINFO_BUF 2048

/* malloc'd error object: numeric status 1 so the CLI can map it to exit != 0. */
static char *fail_json(const char *why) {
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;
    cJSON_AddNumberToObject(obj, "status", 1);
    cJSON_AddStringToObject(obj, "error", why ? why : "sysinfo failed");
    char *out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    return out;
}

/* Numeric argument clamped to [lo, hi]; non-numbers and non-finite values fall
 * back to def. Comparing before the cast keeps the conversion well defined. */
static int arg_int(cJSON *args, const char *name, int def, int lo, int hi) {
    cJSON *v = cJSON_GetObjectItem(args, name);
    if (!v || !cJSON_IsNumber(v)) return def;
    double d = v->valuedouble;
    if (!isfinite(d)) return def;
    if (d <= (double)lo) return lo;
    if (d >= (double)hi) return hi;
    return (int)d;
}

/* Accepts true/false, 1/0 and the strings "true"/"1". */
static int arg_bool(cJSON *args, const char *name) {
    cJSON *v = cJSON_GetObjectItem(args, name);
    if (!v) return 0;
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v) ? 1 : 0;
    if (cJSON_IsNumber(v)) return v->valuedouble != 0.0;
    if (cJSON_IsString(v) && v->valuestring)
        return strcmp(v->valuestring, "true") == 0 ||
               strcmp(v->valuestring, "1") == 0;
    return 0;
}

/* EINTR-safe millisecond sleep; never called with ms <= 0. */
static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        /* restart with the remaining time left in ts */
    }
}

char *execute_sysinfo(cJSON *args) {
    int interval = arg_int(args, "interval_ms", 200, 0, 2000);
    int want_cores = arg_bool(args, "cores");

    ej_sysinfo si;
    if (sysinfo_read(&si) != 0) return fail_json("cannot read /proc");

    int ncpu = si.cpu_count;
    if (ncpu < 1) ncpu = 1;
    if (ncpu > EJ_SYSINFO_MAX_CPU) ncpu = EJ_SYSINFO_MAX_CPU;

    ej_cpu_times before, after;
    ej_cpu_times cbefore[EJ_SYSINFO_MAX_CPU];
    ej_cpu_times cafter[EJ_SYSINFO_MAX_CPU];
    int pct[EJ_SYSINFO_MAX_CPU];

    memset(&before, 0, sizeof(before));
    memset(&after, 0, sizeof(after));
    memset(cbefore, 0, sizeof(cbefore));
    memset(cafter, 0, sizeof(cafter));
    memset(pct, 0, sizeof(pct));

    int have_before = 0;
    if (interval > 0 && sysinfo_cpu_read(&before) == 0) have_before = 1;

    /* interval 0: leave the baseline zeroed so the reported values describe
     * the cumulative-since-boot totals, matching the base JSON's pct. */
    if (want_cores && interval > 0) {
        for (int i = 0; i < ncpu; i++) (void)sysinfo_cpu_read_core(i, &cbefore[i]);
    }

    if (interval > 0) sleep_ms(interval);

    if (sysinfo_cpu_read(&after) != 0 && have_before) after = before;
    if (want_cores) {
        for (int i = 0; i < ncpu; i++) (void)sysinfo_cpu_read_core(i, &cafter[i]);
        (void)sysinfo_cpu_cores_percent(cbefore, cafter, pct, ncpu);
    }

    char stackbuf[SYSINFO_BUF];
    int need = sysinfo_format_json(&si, &after, stackbuf, sizeof(stackbuf));
    if (need < 0) return fail_json("sysinfo format failed");

    char *buf = stackbuf;
    if ((size_t)need >= sizeof(stackbuf)) {
        buf = malloc((size_t)need + 1);
        if (!buf) return fail_json("out of memory");
        if (sysinfo_format_json(&si, &after, buf, (size_t)need + 1) < 0) {
            free(buf);
            return fail_json("sysinfo format failed");
        }
    }

    cJSON *root = cJSON_Parse(buf);
    if (buf != stackbuf) free(buf);
    if (!root) return fail_json("sysinfo JSON parse failed");

    /* Replace the cumulative percentage with the measured interval one. */
    if (interval > 0 && have_before) {
        int measured = 0;
        if (sysinfo_cpu_percent(&before, &after, &measured) == 0) {
            cJSON *cpu = cJSON_GetObjectItem(root, "cpu");
            if (cpu) {
                cJSON *num = cJSON_CreateNumber(measured);
                if (num) {
                    cJSON *old = cJSON_GetObjectItem(cpu, "pct");
                    cJSON_bool ok = old
                        ? cJSON_ReplaceItemInObject(cpu, "pct", num)
                        : cJSON_AddItemToObject(cpu, "pct", num);
                    if (!ok) cJSON_Delete(num);
                }
            }
        }
    }

    if (want_cores) {
        cJSON *arr = cJSON_AddArrayToObject(root, "cores");
        if (arr) {
            for (int i = 0; i < ncpu; i++) {
                int v = pct[i];
                if (v < 0) v = 0;
                if (v > 100) v = 100;
                cJSON_AddItemToArray(arr, cJSON_CreateNumber(v));
            }
        }
    }

    cJSON_AddNumberToObject(root, "status", 0);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}
