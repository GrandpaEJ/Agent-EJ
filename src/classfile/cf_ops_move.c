#include "cf_internal.h"
#include "cf_jvm.h"
#include <stdlib.h>
#include <string.h>

static int emit_move(cf_x *x, uint8_t op, uint32_t a, uint32_t b)
{
    int kind;
    if (op == 0x01) kind = cf_kind_of(x, b);
    else if (op == 0x07) kind = CF_T_OBJ;
    else { /* wide move */
        int k = cf_kind_of(x, b);
        kind = (k == CF_T_DOUBLE) ? CF_T_DOUBLE : CF_T_LONG;
    }
    if (cf_load_kind(x, kind, b) != 0) return -1;
    if (cf_store_kind(x, kind, a) != 0) return -1;
    if (a < x->regs) {
        x->types[a] = (uint8_t)kind;
        x->arr_elem[a] = (b < x->regs) ? x->arr_elem[b] : 0;
    }
    return 0;
}

static int emit_const(cf_x *x, const smali_insn_t *ins, uint32_t a)
{
    uint8_t op = ins->op;
    if (op >= 0x16 && op <= 0x19) { /* wide */
        int k = cf_lookahead_kind(x->m, x->cur, a, x->regs, x->ins_count);
        int kind = (k == CF_T_DOUBLE) ? CF_T_DOUBLE : CF_T_LONG;
        uint64_t bits = (uint64_t)ins->lit;
        if (kind == CF_T_DOUBLE) { if (cf_push_double_bits(x, bits) != 0) return -1; }
        else if (cf_push_long(x, ins->lit) != 0) return -1;
        if (cf_store_kind(x, kind, a) != 0) return -1;
        if (a < x->regs) x->types[a] = (uint8_t)kind;
        return 0;
    }
    int k = cf_lookahead_kind(x->m, x->cur, a, x->regs, x->ins_count);
    int kind = CF_T_INT;
    if (ins->lit == 0 && k == CF_T_OBJ) kind = CF_T_NULL;
    else if (k == CF_T_FLOAT) kind = CF_T_FLOAT;
    if (kind == CF_T_NULL) {
        if (cf_e1(x, JV_ACONST_NULL) != 0) return -1;
    } else if (kind == CF_T_FLOAT) {
        if (cf_push_float_bits(x, (uint32_t)ins->lit) != 0) return -1;
    } else if (cf_push_int(x, (int32_t)ins->lit) != 0) {
        return -1;
    }
    if (cf_store_kind(x, kind, a) != 0) return -1;
    if (a < x->regs) x->types[a] = (uint8_t)kind;
    return 0;
}

/* Moves, returns, constants and string/class constants: opcodes 0x00..0x1c. */
int cf_emit_move_const(cf_x *x, const smali_insn_t *ins)
{
    uint8_t op = ins->op;
    if (op > 0x1c) return 1;
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    char cls[256];
    switch (op) {
    case 0x00: return 0;
    case 0x01: case 0x02: case 0x03:
    case 0x04: case 0x05: case 0x06:
    case 0x07: case 0x08: case 0x09:
        return emit_move(x, op <= 0x03 ? 0x01 : op <= 0x06 ? 0x04 : 0x07, a, b);
    case 0x0a: { /* move-result */
        if (cf_load_slot(x, CF_T_INT, x->res_slot) != 0) return -1;
        if (cf_store_kind(x, CF_T_INT, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_INT;
        return 0;
    }
    case 0x0b: { /* move-result-wide */
        int k = cf_lookahead_kind(x->m, x->cur, a, x->regs, x->ins_count);
        int kind = (k == CF_T_DOUBLE) ? CF_T_DOUBLE : CF_T_LONG;
        if (cf_load_slot(x, kind, x->res_slot) != 0) return -1;
        if (cf_store_kind(x, kind, a) != 0) return -1;
        if (a < x->regs) x->types[a] = (uint8_t)kind;
        return 0;
    }
    case 0x0c: /* move-result-object */
        if (cf_load_slot(x, CF_T_OBJ, x->res_slot) != 0) return -1;
        if (cf_store_kind(x, CF_T_OBJ, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_OBJ;
        return 0;
    case 0x0d: /* move-exception */
        if (cf_store_kind(x, CF_T_OBJ, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_OBJ;
        return 0;
    case 0x0e: return cf_e1(x, JV_RETURN);
    case 0x0f: { /* return */
        int kind = x->ret_kind;
        if (kind == CF_T_UNK) kind = CF_T_INT;
        if (cf_load_kind(x, kind, a) != 0) return -1;
        uint8_t r = kind == CF_T_FLOAT ? JV_FRETURN : kind == CF_T_OBJ ? JV_ARETURN : JV_IRETURN;
        return cf_e1(x, r);
    }
    case 0x10: { /* return-wide */
        int kind = x->ret_kind == CF_T_DOUBLE ? CF_T_DOUBLE : CF_T_LONG;
        if (cf_load_kind(x, kind, a) != 0) return -1;
        return cf_e1(x, kind == CF_T_DOUBLE ? JV_DRETURN : JV_LRETURN);
    }
    case 0x11: /* return-object */
        if (cf_load_kind(x, CF_T_OBJ, a) != 0) return -1;
        return cf_e1(x, JV_ARETURN);
    case 0x12: case 0x13: case 0x14: case 0x15: case 0x16:
    case 0x17: case 0x18: case 0x19:
        return emit_const(x, ins, a);
    case 0x1a: case 0x1b: { /* const-string */
        char *s = cf_unquote_smali(ins->ref_str);
        if (!s) return -1;
        uint16_t si = cf_cp_string(x->cp, s);
        free(s);
        if (cf_ldc(x, si) != 0) return -1;
        if (cf_store_kind(x, CF_T_OBJ, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_OBJ;
        return 0;
    }
    case 0x1c: { /* const-class */
        if (cf_desc_to_internal(ins->ref_str, cls, sizeof(cls)) != 0) return -1;
        uint16_t ci = cf_cp_class(x->cp, cls);
        if (cf_ldc(x, ci) != 0) return -1;
        if (cf_store_kind(x, CF_T_OBJ, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_OBJ;
        return 0;
    }
    default:
        return 1;
    }
}
