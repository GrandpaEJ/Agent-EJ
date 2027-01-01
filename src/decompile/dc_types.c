#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Java expression for register `reg` converted to the Java type of `desc`. */
void dc_val(dcm *x, uint32_t reg, const char *desc, char *out, size_t cap)
{
    char v[32], t[512];
    char c = desc && desc[0] ? desc[0] : 'I';
    switch (c) {
    case 'Z':
        dc_vref(x, reg, CF_T_INT, v, sizeof(v));
        snprintf(out, cap, "(%s != 0)", v);
        return;
    case 'B':
        dc_vref(x, reg, CF_T_INT, v, sizeof(v));
        snprintf(out, cap, "((byte) %s)", v);
        return;
    case 'C':
        dc_vref(x, reg, CF_T_INT, v, sizeof(v));
        snprintf(out, cap, "((char) %s)", v);
        return;
    case 'S':
        dc_vref(x, reg, CF_T_INT, v, sizeof(v));
        snprintf(out, cap, "((short) %s)", v);
        return;
    case 'I':
        dc_vref(x, reg, CF_T_INT, v, sizeof(v));
        snprintf(out, cap, "%s", v);
        return;
    case 'J':
        dc_vref(x, reg, CF_T_LONG, v, sizeof(v));
        snprintf(out, cap, "%s", v);
        return;
    case 'F':
        dc_vref(x, reg, CF_T_FLOAT, v, sizeof(v));
        snprintf(out, cap, "%s", v);
        return;
    case 'D':
        dc_vref(x, reg, CF_T_DOUBLE, v, sizeof(v));
        snprintf(out, cap, "%s", v);
        return;
    case 'L': case '[':
        dc_vref(x, reg, CF_T_OBJ, v, sizeof(v));
        dc_jtype(desc, t, sizeof(t));
        snprintf(out, cap, "((%s) %s)", t, v);
        return;
    default:
        snprintf(out, cap, "0");
        return;
    }
}

/* Assigns expression `expr` (already of the Java type for `desc`) into the
 * canonical register variable. */
void dc_store(dcm *x, uint32_t reg, const char *desc, const char *expr)
{
    char v[32];
    char c = desc && desc[0] ? desc[0] : 'I';
    switch (c) {
    case 'Z':
        dc_vref(x, reg, CF_T_INT, v, sizeof(v));
        dcsb_add(&x->body, "    %s = (%s ? 1 : 0);\n", v, expr);
        return;
    case 'B': case 'C': case 'S': case 'I':
        dc_vref(x, reg, CF_T_INT, v, sizeof(v));
        dcsb_add(&x->body, "    %s = %s;\n", v, expr);
        return;
    case 'J':
        dc_vref(x, reg, CF_T_LONG, v, sizeof(v));
        dcsb_add(&x->body, "    %s = %s;\n", v, expr);
        return;
    case 'F':
        dc_vref(x, reg, CF_T_FLOAT, v, sizeof(v));
        dcsb_add(&x->body, "    %s = %s;\n", v, expr);
        return;
    case 'D':
        dc_vref(x, reg, CF_T_DOUBLE, v, sizeof(v));
        dcsb_add(&x->body, "    %s = %s;\n", v, expr);
        return;
    default:
        dc_vref(x, reg, CF_T_OBJ, v, sizeof(v));
        dcsb_add(&x->body, "    %s = %s;\n", v, expr);
        return;
    }
}

void dc_expr_stmt(dcm *x, const char *expr, const char *desc)
{
    (void)desc;
    dcsb_add(&x->body, "    %s;\n", expr);
}
