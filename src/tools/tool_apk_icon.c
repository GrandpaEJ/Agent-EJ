/* Agent tools for MT-style launcher icon listing and replacement. */
#include "tools.h"
#include "tools_internal.h"
#include "formats.h"
#include "apk_icon.h"
#include <stdlib.h>
#include <string.h>

static char *icon_json(cJSON *res) {
    char *s = cJSON_PrintUnformatted(res);
    cJSON_Delete(res);
    return s;
}

static char *icon_error(const char *msg) {
    cJSON *res = cJSON_CreateObject();
    if (!res) return strdup("{\"status\":1,\"error\":\"out of memory\"}");
    cJSON_AddNumberToObject(res, "status", 1);
    cJSON_AddStringToObject(res, "error", msg);
    cJSON_AddNumberToObject(res, "replaced", 0);
    cJSON_AddArrayToObject(res, "entries");
    return icon_json(res);
}

char *execute_apk_icon_list(cJSON *args) {
    cJSON *p = cJSON_GetObjectItem(args, "path");
    if (!p || !cJSON_IsString(p) || !p->valuestring[0])
        return icon_error("missing path");

    apk_icon_entry entries[64];
    int n = apk_icon_list(p->valuestring, entries, 64);
    if (n < 0) return icon_error("cannot read APK or its AndroidManifest.xml");

    cJSON *res = cJSON_CreateObject();
    if (!res) return strdup("{\"status\":1,\"error\":\"out of memory\"}");
    cJSON_AddNumberToObject(res, "status", 0);
    cJSON_AddNumberToObject(res, "count", n);
    cJSON *arr = cJSON_AddArrayToObject(res, "entries");
    for (int i = 0; i < n && arr; i++) {
        cJSON *it = cJSON_CreateObject();
        if (!it) break;
        cJSON_AddStringToObject(it, "entry", entries[i].entry);
        cJSON_AddStringToObject(it, "config", entries[i].config);
        cJSON_AddBoolToObject(it, "is_icon", entries[i].is_icon ? 1 : 0);
        cJSON_AddItemToArray(arr, it);
    }
    return icon_json(res);
}

char *execute_apk_icon_replace(cJSON *args) {
    cJSON *path = cJSON_GetObjectItem(args, "path");
    cJSON *png = cJSON_GetObjectItem(args, "png");
    cJSON *out = cJSON_GetObjectItem(args, "out");
    if (!path || !cJSON_IsString(path) || !png || !cJSON_IsString(png) ||
        !out || !cJSON_IsString(out))
        return icon_error("missing path, png or out");

    cJSON *e = cJSON_GetObjectItem(args, "entry");
    cJSON *k = cJSON_GetObjectItem(args, "key");
    cJSON *c = cJSON_GetObjectItem(args, "cert");
    const char *entry = (e && cJSON_IsString(e) && e->valuestring[0]) ? e->valuestring : NULL;
    const char *key = (k && cJSON_IsString(k) && k->valuestring[0]) ? k->valuestring : NULL;
    const char *cert = (c && cJSON_IsString(c)) ? c->valuestring : NULL;

    apk_icon_entry entries[64];
    int n = apk_icon_list(path->valuestring, entries, 64);
    int replaced = 0;
    int rc = apk_icon_replace(path->valuestring, png->valuestring, entry,
                              out->valuestring, key, cert, &replaced);
    if (rc != 0) {
        const char *msg = rc == APK_ICON_ERR_NO_ICON
            ? "no replaceable raster launcher icon (adaptive XML icons are unsupported)"
            : rc == APK_ICON_ERR_IMAGE
            ? "input is not PNG/WebP or the explicit entry is not a raster icon"
            : rc == APK_ICON_ERR_SIGN
            ? "APK signing failed"
            : "cannot read input APK/image or write the output APK";
        return icon_error(msg);
    }

    cJSON *res = cJSON_CreateObject();
    if (!res) return strdup("{\"status\":1,\"error\":\"out of memory\"}");
    cJSON_AddNumberToObject(res, "status", 0);
    cJSON_AddNumberToObject(res, "replaced", replaced);
    cJSON_AddStringToObject(res, "output", out->valuestring);
    cJSON_AddBoolToObject(res, "signed", key ? 1 : 0);
    cJSON *arr = cJSON_AddArrayToObject(res, "entries");
    if (entry && arr) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(entry));
    } else {
        for (int i = 0; i < n && arr; i++) {
            if (!entries[i].is_icon) continue;
            cJSON_AddItemToArray(arr, cJSON_CreateString(entries[i].entry));
        }
    }
    return icon_json(res);
}
