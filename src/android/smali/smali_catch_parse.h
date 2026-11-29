#ifndef SMALI_CATCH_PARSE_H
#define SMALI_CATCH_PARSE_H

#include "smali_types.h"

/* Parse a .catch/.catchall directive after the directive token, consuming
 * "<type> {<from> .. <to>} <handler>" (or the .catchall form without a type).
 * All three labels are required; a malformed directive is reported through
 * smali_fail_at() and -1 is returned without touching *out. */
int smali_parse_catch(char **p, uint32_t line, int is_catchall, smali_catch_t *out);

#endif
