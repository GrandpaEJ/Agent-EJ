#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void assign(dcm *x, uint32_t reg, int kind, const char *expr)
{
    char v[32];
    dc_vref(x, reg, kind, v, sizeof(v));
    dcsb_add(&x->body, "    %s = %s;\n", v, expr);
}

static void store_desc(dcm *x, uint32_t reg, const char *desc, const char *expr)
{
    dc_store(x, reg, desc, expr);
}

static int emit_field(dcm *x, const smali_insn_t *ins, uint8_t op)
{
    char cls[256], nm[256], desc[512], owner[512], fld[256];
    if (cf_parse_field_ref(ins->ref_str, cls, sizeof(cls), nm, sizeof(nm),
                           desc, sizeof(desc)) != 0) {
        dc_fail(x, "bad field ref");
        return -1;
    }
    dc_jname(cls, owner, sizeof(owner));
    dc_ident(nm, fld, sizeof(fld));
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    char vb[32], acc[900];
    if (op >= 0x52 && op <= 0x58) { /* iget */
        dc_vref(x, b, CF_T_OBJ, vb, sizeof(vb));
        snprintf(acc, sizeof(acc), "((%s) %s).%s", owner, vb, fld);
        store_desc(x, a, desc, acc);
        return 0;
    }
    if (op >= 0x60 && op <= 0x66) { /* sget */
        snprintf(acc, sizeof(acc), "%s.%s", owner, fld);
        store_desc(x, a, desc, acc);
        return 0;
    }
    if (op >= 0x59 && op <= 0x5f) { /* iput */
        char val[900];
        dc_val(x, a, desc, val, sizeof(val));
        dc_vref(x, b, CF_T_OBJ, vb, sizeof(vb));
        dcsb_add(&x->body, "    ((%s) %s).%s = %s;\n", owner, vb, fld, val);
        return 0;
    }
    if (op >= 0x67 && op <= 0x6d) { /* sput */
        char val[900];
        dc_val(x, a, desc, val, sizeof(val));
        dcsb_add(&x->body, "    %s.%s = %s;\n", owner, fld, val);
        return 0;
    }
    return 1;
}

static int emit_arr_op(dcm *x, uint32_t ri, const smali_insn_t *ins, uint8_t op)
{
    uint32_t raw = x->orig[ri];
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    uint32_t c = cf_reg(ins->vC, x->regs, x->ins_count);
    const char *desc = dc_arr_desc(x, raw, b);
    if (!desc || desc[0] != '[') {
        dc_fail(x, "unknown array type at insn %u", raw);
        return 1;
    }
    const char *elem = desc + 1;
    char at[512], vb[32], vc[32];
    dc_jtype(desc, at, sizeof(at));
    dc_vref(x, b, CF_T_OBJ, vb, sizeof(vb));
    dc_vref(x, c, CF_T_INT, vc, sizeof(vc));
    if (op >= 0x44 && op <= 0x4a) { /* aget */
        char expr[1100], val[1200];
        snprintf(expr, sizeof(expr), "((%s) %s)[%s]", at, vb, vc);
        if (op == 0x47) { /* aget-boolean */
            snprintf(val, sizeof(val), "(%s ? 1 : 0)", expr);
            assign(x, a, CF_T_INT, val);
            return 0;
        }
        store_desc(x, a, elem, expr);
        return 0;
    }
    if (op >= 0x4b && op <= 0x51) { /* aput */
        char eval[900];
        if (op == 0x4e) { /* aput-boolean: value is int 0/1 */
            char v[32];
            dc_vref(x, a, CF_T_INT, v, sizeof(v));
            snprintf(eval, sizeof(eval), "(%s != 0)", v);
        } else {
            dc_val(x, a, elem, eval, sizeof(eval));
        }
        dcsb_add(&x->body, "    ((%s) %s)[%s] = %s;\n", at, vb, vc, eval);
        return 0;
    }
    return 1;
}

int dc_emit_mem(dcm *x, uint32_t ri)
{
    const smali_insn_t *ins = &x->m->insns[x->orig[ri]];
    uint8_t op = ins->op;
    if (op >= 0x44 && op <= 0x51) return emit_arr_op(x, ri, ins, op);
    if (op >= 0x52 && op <= 0x6d) return emit_field(x, ins, op);
    return 1;
}
