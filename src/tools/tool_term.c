/*
 * tool_term.c — one-shot command execution on a real PTY.
 *
 * Registered tool name (not wired up in this patch): "term_exec".
 * Arguments: command (string, required), timeout_ms (number, default 15000,
 * clamped to 1..120000).  Result:
 *   {"status":0,"exit_code":<0..255 or 124>,"output":"..."}
 * status is 0 whenever the engine ran the command (including nonzero exits
 * and timeouts); 1 means the PTY engine itself failed.  "output" contains
 * combined stdout+stderr with control bytes JSON-escaped by cJSON.
 */

#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include "cJSON.h"
#include "term.h"
#include "tools_internal.h"

#include <stdlib.h>
#include <string.h>

char *execute_term_exec(cJSON *args);

static char *term_json(int status, int exit_code, const char *output,
                       const char *error) {
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;
    cJSON_AddNumberToObject(obj, "status", status);
    cJSON_AddNumberToObject(obj, "exit_code", exit_code);
    cJSON_AddStringToObject(obj, "output", output ? output : "");
    if (error) cJSON_AddStringToObject(obj, "error", error);
    char *str = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    return str;
}

/* Default 15000 ms, hard maximum 120000 ms; NaN keeps the default. */
static int timeout_arg(cJSON *args) {
    cJSON *v = args ? cJSON_GetObjectItem(args, "timeout_ms") : NULL;
    if (!v || !cJSON_IsNumber(v)) return 15000;
    double d = v->valuedouble;
    if (d != d) return 15000;
    if (d > 120000.0) return 120000;
    if (d < 1.0) return 1;
    return (int)d;
}

char *execute_term_exec(cJSON *args) {
    cJSON *cmd = args ? cJSON_GetObjectItem(args, "command") : NULL;
    if (!cmd || !cJSON_IsString(cmd) || !cmd->valuestring)
        return term_json(1, -1, "", "missing command");

    char *out = NULL;
    size_t len = 0;
    int code = -1;
    int rc = term_exec(cmd->valuestring, timeout_arg(args), &out, &len, &code);
    if (rc == 1) {
        free(out);
        return term_json(1, -1, "", "terminal engine failure");
    }

    /* PTY output is arbitrary bytes; cJSON strings stop at NUL. */
    if (out) {
        for (size_t i = 0; i < len; i++)
            if (out[i] == '\0') out[i] = ' ';
    }
    char *res = term_json(0, code, out ? out : "", NULL);
    free(out);
    return res;
}
