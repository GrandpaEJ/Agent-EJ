/*
 * tool_ftp_client.c - agent wrapper for the native FTP client.  Not
 * registered yet (see the wiring lines at the bottom of this file).  The
 * client itself lives in src/net/ftp_client*.c.
 */
#define _POSIX_C_SOURCE 200809L

#include "ftp_client.h"
#include "cJSON.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char *arg_str(cJSON *args, const char *name)
{
    cJSON *v = cJSON_GetObjectItem(args, name);
    if (!v || !cJSON_IsString(v) || !v->valuestring) return NULL;
    return v->valuestring;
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

static char *finish(cJSON *obj)
{
    char *out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    return out;
}

static char *fail_json(const char *action, const char *why)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;
    cJSON_AddNumberToObject(obj, "status", 1);
    if (action) cJSON_AddStringToObject(obj, "action", action);
    cJSON_AddStringToObject(obj, "error", why ? why : "ftp client failed");
    return finish(obj);
}

static cJSON *ok_json(const char *action, const char *host, int port)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;
    cJSON_AddNumberToObject(obj, "status", 0);
    cJSON_AddStringToObject(obj, "action", action);
    cJSON_AddStringToObject(obj, "host", host);
    cJSON_AddNumberToObject(obj, "port", port);
    return obj;
}

static void free_names(char **names, int count)
{
    int i;
    for (i = 0; i < count; i++) free(names[i]);
    free(names);
}

static int known_action(const char *action)
{
    static const char *const names[] = {
        "list", "get", "put", "delete", "rename", "mkdir", "pwd"
    };
    size_t i;
    for (i = 0; i < sizeof names / sizeof names[0]; i++)
        if (strcmp(action, names[i]) == 0) return 1;
    return 0;
}

char *execute_ftp_client(cJSON *args)
{
    const char *action, *host, *user, *pass, *remote, *local, *to;
    int port;
    char err[256];
    ftp_client *c;

    if (!args) return fail_json(NULL, "arguments are required");
    action = arg_str(args, "action");
    host = arg_str(args, "host");
    if (!action || !*action) return fail_json(NULL, "action is required");
    if (!host || !*host) return fail_json(action, "host is required");
    if (!known_action(action)) return fail_json(action, "unknown action");
    user = arg_str(args, "user");
    pass = arg_str(args, "pass");
    remote = arg_str(args, "remote");
    local = arg_str(args, "local");
    to = arg_str(args, "to");
    port = arg_int(args, "port", 2121, 1, 65535);

    c = ftp_connect(host, port, user, pass, err, sizeof err);
    if (!c) return fail_json(action, err[0] ? err : "cannot connect");

    if (strcmp(action, "list") == 0) {
        char **names = NULL;
        int count = 0, i;
        cJSON *obj, *arr;
        if (ftp_list(c, remote, &names, &count) != 0) {
            char why[256];
            snprintf(why, sizeof why, "%s", ftp_error(c));
            ftp_close(c);
            return fail_json(action, why);
        }
        obj = ok_json(action, host, port);
        if (!obj) {
            free_names(names, count);
            ftp_close(c);
            return NULL;
        }
        arr = cJSON_AddArrayToObject(obj, "entries");
        if (!arr) {
            free_names(names, count);
            cJSON_Delete(obj);
            ftp_close(c);
            return NULL;
        }
        for (i = 0; i < count; i++) {
            cJSON *s = cJSON_CreateString(names[i]);
            if (!s) {
                free_names(names, count);
                cJSON_Delete(obj);
                ftp_close(c);
                return NULL;
            }
            cJSON_AddItemToArray(arr, s);
        }
        cJSON_AddNumberToObject(obj, "count", count);
        free_names(names, count);
        ftp_close(c);
        return finish(obj);
    }

    if (strcmp(action, "pwd") == 0) {
        char path[4096];
        cJSON *obj;
        if (ftp_pwd(c, path, sizeof path) != 0) {
            char why[256];
            snprintf(why, sizeof why, "%s", ftp_error(c));
            ftp_close(c);
            return fail_json(action, why);
        }
        obj = ok_json(action, host, port);
        if (!obj) {
            ftp_close(c);
            return NULL;
        }
        cJSON_AddStringToObject(obj, "path", path);
        ftp_close(c);
        return finish(obj);
    }

    if (strcmp(action, "get") == 0) {
        struct stat st;
        cJSON *obj;
        double bytes = 0;
        if (!remote || !local) {
            ftp_close(c);
            return fail_json(action, "remote and local are required");
        }
        if (ftp_download(c, remote, local) != 0) {
            char why[256];
            snprintf(why, sizeof why, "%s", ftp_error(c));
            ftp_close(c);
            return fail_json(action, why);
        }
        if (stat(local, &st) == 0) bytes = (double)st.st_size;
        obj = ok_json(action, host, port);
        if (!obj) {
            ftp_close(c);
            return NULL;
        }
        cJSON_AddStringToObject(obj, "remote", remote);
        cJSON_AddStringToObject(obj, "local", local);
        cJSON_AddNumberToObject(obj, "bytes", bytes);
        ftp_close(c);
        return finish(obj);
    }

    if (strcmp(action, "put") == 0) {
        struct stat st;
        cJSON *obj;
        double bytes = 0;
        if (!remote || !local) {
            ftp_close(c);
            return fail_json(action, "remote and local are required");
        }
        if (stat(local, &st) == 0) bytes = (double)st.st_size;
        if (ftp_upload(c, local, remote) != 0) {
            char why[256];
            snprintf(why, sizeof why, "%s", ftp_error(c));
            ftp_close(c);
            return fail_json(action, why);
        }
        obj = ok_json(action, host, port);
        if (!obj) {
            ftp_close(c);
            return NULL;
        }
        cJSON_AddStringToObject(obj, "remote", remote);
        cJSON_AddStringToObject(obj, "local", local);
        cJSON_AddNumberToObject(obj, "bytes", bytes);
        ftp_close(c);
        return finish(obj);
    }

    if (strcmp(action, "rename") == 0) {
        cJSON *obj;
        if (!remote || !to) {
            ftp_close(c);
            return fail_json(action, "remote and to are required");
        }
        if (ftp_rename(c, remote, to) != 0) {
            char why[256];
            snprintf(why, sizeof why, "%s", ftp_error(c));
            ftp_close(c);
            return fail_json(action, why);
        }
        obj = ok_json(action, host, port);
        if (!obj) {
            ftp_close(c);
            return NULL;
        }
        cJSON_AddStringToObject(obj, "from", remote);
        cJSON_AddStringToObject(obj, "to", to);
        ftp_close(c);
        return finish(obj);
    }

    if (strcmp(action, "delete") == 0 || strcmp(action, "mkdir") == 0) {
        cJSON *obj;
        int rc, is_mkdir = action[0] == 'm';
        if (!remote) {
            ftp_close(c);
            return fail_json(action, "remote is required");
        }
        rc = is_mkdir ? ftp_mkdir(c, remote) : ftp_delete(c, remote);
        if (rc != 0) {
            char why[256];
            snprintf(why, sizeof why, "%s", ftp_error(c));
            ftp_close(c);
            return fail_json(action, why);
        }
        obj = ok_json(action, host, port);
        if (!obj) {
            ftp_close(c);
            return NULL;
        }
        cJSON_AddStringToObject(obj, "remote", remote);
        cJSON_AddBoolToObject(obj, "done", 1);
        ftp_close(c);
        return finish(obj);
    }

    ftp_close(c);
    return fail_json(action, "unknown action");
}

/*
 * Wiring (deliberately not applied; report these lines to the integrator):
 *   include/tools_internal.h:
 *     char* execute_ftp_client(cJSON* args);
 *   src/tools/tool_exec_ext.c (ext_table, after ftp_serve):
 *     { "ftp_client", execute_ftp_client },
 *   src/tools/tool_schema_extra.c (after ftp_serve):
 *     {"name":"ftp_client","description":"Connect to an FTP server and list,
 *      download, upload, delete, rename, mkdir or print the working
 *      directory","parameters":{"type":"object","properties":{
 *      "action":{"type":"string","enum":["list","get","put","delete",
 *      "rename","mkdir","pwd"]},"host":{"type":"string"},
 *      "port":{"type":"integer"},"user":{"type":"string"},
 *      "pass":{"type":"string"},"remote":{"type":"string"},
 *      "local":{"type":"string"},"to":{"type":"string"}},
 *      "required":["action","host"]}}
 */
