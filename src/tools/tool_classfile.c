/* dex_to_jar: convert every class of a .dex file into a JVM class inside a
 * ZIP/JAR archive using the native smali -> bytecode translator. */
#include "tools.h"
#include "classfile.h"
#include <stdlib.h>
#include <string.h>

char *execute_dex_to_jar(cJSON *args)
{
    cJSON *path = cJSON_GetObjectItem(args, "path");
    cJSON *out = cJSON_GetObjectItem(args, "out");
    cJSON *res = cJSON_CreateObject();
    if (!res) return strdup("{\"error\":\"out of memory\"}");
    if (!path || !cJSON_IsString(path) || !out || !cJSON_IsString(out)) {
        cJSON_AddStringToObject(res, "error", "Missing path or out");
        char *s = cJSON_PrintUnformatted(res);
        cJSON_Delete(res);
        return s;
    }
    int rc = dex_to_jar(path->valuestring, out->valuestring);
    cJSON_AddNumberToObject(res, "status", rc);
    if (rc == 0) {
        cJSON_AddStringToObject(res, "output", out->valuestring);
    } else {
        const char *err = cf_last_error();
        cJSON_AddStringToObject(res, "error", (err && err[0]) ? err : "dex_to_jar failed");
    }
    char *s = cJSON_PrintUnformatted(res);
    cJSON_Delete(res);
    return s;
}

char *execute_jar_to_dex(cJSON *args)
{
    cJSON *path = cJSON_GetObjectItem(args, "path");
    cJSON *out = cJSON_GetObjectItem(args, "out");
    cJSON *res = cJSON_CreateObject();
    if (!res) return strdup("{\"error\":\"out of memory\"}");
    if (!path || !cJSON_IsString(path) || !out || !cJSON_IsString(out)) {
        cJSON_AddStringToObject(res, "error", "Missing path or out");
        char *s = cJSON_PrintUnformatted(res);
        cJSON_Delete(res);
        return s;
    }
    char report[128] = "";
    int rc = jar_to_dex(path->valuestring, out->valuestring, report, sizeof(report));
    cJSON_AddNumberToObject(res, "status", rc);
    if (rc == 0) {
        cJSON_AddStringToObject(res, "output", out->valuestring);
        cJSON_AddStringToObject(res, "report", report);
    } else {
        const char *err = cf_last_error();
        cJSON_AddStringToObject(res, "error", (err && err[0]) ? err : "jar_to_dex failed");
    }
    char *s = cJSON_PrintUnformatted(res);
    cJSON_Delete(res);
    return s;
}
