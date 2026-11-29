/*
 * tool_ftp.c - blocking wrapper: share a directory over the LAN for a bounded
 * duration.  Not registered yet (see the integration lines at the bottom of
 * this file).  The server itself lives in src/net/ftp_server*.c.
 */
#define _POSIX_C_SOURCE 200809L

#include "ftp_server.h"
#include "cJSON.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *fail_json(const char *why)
{
    cJSON *obj = cJSON_CreateObject();
    char *out;
    if (!obj) return NULL;
    cJSON_AddStringToObject(obj, "status", "error");
    cJSON_AddStringToObject(obj, "error", why ? why : "ftp serve failed");
    out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    return out;
}

static int arg_int(cJSON *args, const char *name, int def, int lo, int hi)
{
    cJSON *v = cJSON_GetObjectItem(args, name);
    double d;
    if (!v || !cJSON_IsNumber(v)) return def;
    d = v->valuedouble;
    if (!isfinite(d)) return def;
    if (d <= (double)lo) return lo;
    if (d >= (double)hi) return hi;
    return (int)d;
}

static int arg_bool(cJSON *args, const char *name)
{
    cJSON *v = cJSON_GetObjectItem(args, name);
    if (!v) return 0;
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v) ? 1 : 0;
    if (cJSON_IsNumber(v)) return v->valuedouble != 0.0;
    if (cJSON_IsString(v) && v->valuestring)
        return strcmp(v->valuestring, "true") == 0 ||
               strcmp(v->valuestring, "1") == 0;
    return 0;
}

static const char *arg_str(cJSON *args, const char *name)
{
    cJSON *v = cJSON_GetObjectItem(args, name);
    if (!v || !cJSON_IsString(v) || !v->valuestring) return NULL;
    return v->valuestring;
}

char *execute_ftp_serve(cJSON *args)
{
    const char *root, *user, *pass;
    int duration, port, max_clients, read_only;
    volatile int stop = 0;
    volatile int bound = 0;
    unsigned long requests = 0;
    ftp_config cfg;
    cJSON *obj;
    char url[128];
    char *out;

    if (!args) return fail_json("root is required");
    root = arg_str(args, "root");
    user = arg_str(args, "user");
    pass = arg_str(args, "pass");
    duration = arg_int(args, "duration_ms", 5000, 1, 60000);
    port = arg_int(args, "port", 2121, 0, 65535);
    max_clients = arg_int(args, "max_clients", 4, 1, 8);
    read_only = arg_bool(args, "read_only");
    if (!root || root[0] == '\0')
        return fail_json("root is required");

    memset(&cfg, 0, sizeof cfg);
    cfg.root = root;
    cfg.port = port;
    cfg.user = user;
    cfg.pass = pass;
    cfg.read_only = read_only;
    cfg.max_clients = max_clients;
    cfg.stop = &stop;

    if (ftp_serve_for(&cfg, duration, &bound, &requests) != 0)
        return fail_json("cannot start FTP server (root/port)");

    snprintf(url, sizeof url, "ftp://127.0.0.1:%d/", bound > 0 ? bound : port);
    obj = cJSON_CreateObject();
    if (!obj) return NULL;
    cJSON_AddStringToObject(obj, "status", "success");
    cJSON_AddStringToObject(obj, "url", url);
    cJSON_AddNumberToObject(obj, "port", bound > 0 ? bound : port);
    cJSON_AddStringToObject(obj, "root", root);
    cJSON_AddBoolToObject(obj, "read_only", read_only != 0);
    cJSON_AddNumberToObject(obj, "duration_ms", duration);
    cJSON_AddNumberToObject(obj, "requests", (double)requests);
    cJSON_AddBoolToObject(obj, "tls", 0);
    out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    return out;
}

/*
 * Wiring (deliberately not applied; report these lines to the integrator):
 *   include/tools_internal.h:
 *     char* execute_ftp_serve(cJSON* args);
 *   src/tools/tool_dispatch.c (after execute_verify_apk):
 *     if (strcmp(name, "ftp_serve") == 0) return execute_ftp_serve(args);
 *   src/tools/tool_schema_extra.c:
 *     {"name":"ftp_serve","description":"Share a directory over FTP for a
 *      bounded time","parameters":{"type":"object","properties":{
 *      "root":{"type":"string"},"port":{"type":"integer"},
 *      "user":{"type":"string"},"pass":{"type":"string"},
 *      "read_only":{"type":"boolean"},"duration_ms":{"type":"integer"}},
 *      "required":["root"]}}
 */
