#include "smali_catch_parse.h"
#include "smali_lexer.h"
#include "smali_error.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define CATCH_LABEL_MAX 1024

/* A label token is ":" followed by a non-empty name.  Reject whitespace and
 * brace/comma/# characters so a truncated range cannot be mistaken for one. */
static int catch_label_ok(const char *s) {
    if (!s || s[0] != ':' || s[1] == '\0' || strlen(s) > CATCH_LABEL_MAX) return 0;
    for (const char *q = s + 1; *q; q++) {
        unsigned char c = (unsigned char)*q;
        if (isspace(c) || c == '{' || c == '}' || c == ',' || c == '#') return 0;
    }
    return 1;
}

static char *trim_dup(const char *begin, const char *end) {
    while (begin < end && (*begin == ' ' || *begin == '\t')) begin++;
    while (end > begin && (end[-1] == ' ' || end[-1] == '\t')) end--;
    if (begin >= end) return NULL;
    size_t n = (size_t)(end - begin);
    char *s = malloc(n + 1);
    if (!s) return NULL;
    memcpy(s, begin, n);
    s[n] = '\0';
    return s;
}

int smali_parse_catch(char **p, uint32_t line, int is_catchall, smali_catch_t *out) {
    char *type = NULL, *start = NULL, *end = NULL, *handler = NULL;
    char *range = NULL;
    memset(out, 0, sizeof(*out));

    if (!is_catchall) {
        type = smali_next_token(p);
        size_t tl = type ? strlen(type) : 0;
        if (!type || tl < 3 || type[0] != 'L' || type[tl - 1] != ';') {
            smali_fail_at(line, "malformed .catch (expected <type> {<from> .. <to>} <handler>)");
            goto fail;
        }
    }

    range = smali_next_token(p);
    if (!range) {
        smali_fail_at(line, "malformed %s: missing try range", is_catchall ? ".catchall" : ".catch");
        goto fail;
    }
    {
        size_t rl = strlen(range);
        char *dots = strstr(range, "..");
        if (rl < 6 || range[0] != '{' || range[rl - 1] != '}' ||
            !dots || dots <= range + 1 || dots + 2 >= range + rl - 1) {
            smali_fail_at(line, "malformed %s try range '%s' (expected {<from> .. <to>})",
                          is_catchall ? ".catchall" : ".catch", range);
            goto fail;
        }
        start = trim_dup(range + 1, dots);
        end = trim_dup(dots + 2, range + rl - 1);
    }
    if (!catch_label_ok(start) || !catch_label_ok(end)) {
        smali_fail_at(line, "malformed %s try range (expected {<from> .. <to>})",
                      is_catchall ? ".catchall" : ".catch");
        goto fail;
    }

    handler = smali_next_token(p);
    if (!catch_label_ok(handler)) {
        smali_fail_at(line, "malformed %s: missing or invalid handler label",
                      is_catchall ? ".catchall" : ".catch");
        goto fail;
    }

    out->type = type;
    out->start_label = start;
    out->end_label = end;
    out->handler_label = handler;
    free(range);
    return 0;

fail:
    free(type);
    free(start);
    free(end);
    free(handler);
    free(range);
    return -1;
}
