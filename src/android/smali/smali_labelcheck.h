#ifndef SMALI_LABELCHECK_H
#define SMALI_LABELCHECK_H

#include "smali_types.h"

/* Second pass over a parsed method: every branch, switch target, catch range
 * and catch handler must name a label defined in this method.  Returns 0 when
 * all references resolve, or -1 after recording each unresolved reference via
 * smali_fail_at().  Must run before encoding so a missing label is never
 * silently encoded as offset +0. */
int smali_validate_method_labels(smali_method_def_t *m);

#endif
