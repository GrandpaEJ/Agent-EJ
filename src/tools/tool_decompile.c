#include "tools_internal.h"
#include "decompile.h"
#include <stdlib.h>
#include <string.h>

char *execute_decompile_java(cJSON *args)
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
    char report[192] = "";
    int rc = decompile_dex(path->valuestring, out->valuestring, report, sizeof(report));
    cJSON_AddNumberToObject(res, "status", rc);
    if (rc == 0) {
        cJSON_AddStringToObject(res, "output", out->valuestring);
        cJSON_AddStringToObject(res, "report", report);
    } else {
        const char *err = dc_last_error();
        cJSON_AddStringToObject(res, "error", (err && err[0]) ? err : "decompile_dex failed");
    }
    char *s = cJSON_PrintUnformatted(res);
    cJSON_Delete(res);
    return s;
}
