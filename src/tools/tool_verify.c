/* verify_apk: native APK integrity + signature report.  The heavy lifting is
 * in src/android/apk/format_apk_verify*.c; this file only maps the
 * apk_verify_result verdicts to JSON. */
#include "tools_internal.h"
#include "apk_verify.h"
#include <stdlib.h>
#include <string.h>

static char *fail(const char *msg)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return strdup("{\"status\":1,\"error\":\"out of memory\"}");
    cJSON_AddNumberToObject(o, "status", 1);
    cJSON_AddStringToObject(o, "error", msg);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s ? s : strdup("{\"status\":1,\"error\":\"out of memory\"}");
}

char *execute_verify_apk(cJSON *args)
{
    cJSON *p = cJSON_GetObjectItemCaseSensitive(args, "path");
    if (!p || !cJSON_IsString(p) || !p->valuestring || !p->valuestring[0])
        return fail("Missing path");
    apk_verify_result r;
    if (apk_verify_file(p->valuestring, &r) != 0)
        return fail("Cannot read APK (missing, empty or unreadable)");
    cJSON *o = cJSON_CreateObject();
    if (!o) return fail("out of memory");
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddNumberToObject(o, "v1", r.v1);
    cJSON_AddNumberToObject(o, "v2", r.v2);
    cJSON_AddNumberToObject(o, "v3", r.v3);
    cJSON_AddNumberToObject(o, "v31", r.v31);
    cJSON_AddNumberToObject(o, "zip_ok", r.zip_ok);
    cJSON_AddNumberToObject(o, "cert_count", r.cert_count);
    cJSON_AddStringToObject(o, "cert_sha256", r.cert_sha256);
    cJSON_AddStringToObject(o, "cert_subject", r.cert_subject);
    cJSON_AddNumberToObject(o, "min_sdk", r.min_sdk);
    cJSON_AddNumberToObject(o, "max_sdk", r.max_sdk);
    cJSON_AddStringToObject(o, "error", r.error);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s ? s : fail("out of memory");
}
