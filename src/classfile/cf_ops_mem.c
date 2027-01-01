#include "cf_internal.h"
#include "cf_jvm.h"
#include <string.h>

/* aget vA, vB(array), vC(index) */
static int emit_aget(cf_x *x, uint8_t op, uint32_t a, uint32_t b, uint32_t c)
{
    int kind = op == 0x46 ? CF_T_OBJ : op == 0x45 ? CF_T_LONG : CF_T_INT;
    if (op == 0x45) {
        int hint = cf_lookahead_kind(x->m, x->cur, a, x->regs, x->ins_count);
        if (hint == CF_T_DOUBLE) kind = CF_T_DOUBLE;
    }
    if (cf_load_kind(x, CF_T_OBJ, b) != 0) return -1;
    if (cf_load_kind(x, CF_T_INT, c) != 0) return -1;
    if (op == 0x46) {
        /* Need element kind for the *aload opcode: objects and arrays use
         * aaload; verify the array's descriptor is unknown here, so aaload. */
        if (cf_e1(x, 0x32) != 0) return -1;
    } else {
        uint8_t jv = op == 0x45 ? (kind == CF_T_DOUBLE ? 0x31 : 0x2f)
                  : op == 0x47 ? 0x33 : op == 0x48 ? 0x33
                  : op == 0x49 ? 0x34 : op == 0x4a ? 0x35 : JV_IALOAD;
        if (cf_e1(x, jv) != 0) return -1;
    }
    if (cf_store_kind(x, kind, a) != 0) return -1;
    if (a < x->regs) x->types[a] = (uint8_t)kind;
    return 0;
}

/* aput vA(value), vB(array), vC(index) */
static int emit_aput(cf_x *x, uint8_t op, uint32_t a, uint32_t b, uint32_t c)
{
    int kind = op == 0x4d ? CF_T_OBJ : op == 0x4c ? CF_T_LONG : CF_T_INT;
    if (op == 0x4c) {
        int k = cf_kind_of(x, a);
        kind = (k == CF_T_DOUBLE) ? CF_T_DOUBLE : CF_T_LONG;
    }
    if (cf_load_kind(x, CF_T_OBJ, b) != 0) return -1;
    if (cf_load_kind(x, CF_T_INT, c) != 0) return -1;
    if (cf_load_kind(x, kind, a) != 0) return -1;
    uint8_t jv = op == 0x4c ? (kind == CF_T_DOUBLE ? 0x52 : 0x50)
              : op == 0x4d ? 0x53
              : op == 0x4e ? 0x54 : op == 0x4f ? 0x55
              : op == 0x50 ? 0x56 : JV_IASTORE;
    return cf_e1(x, jv);
}

/* iget/iput/sget/sput */
static int emit_field(cf_x *x, uint8_t op, uint32_t a, uint32_t b)
{
    char cls[256], nm[256], desc[512];
    if (cf_parse_field_ref(x->m->insns[x->cur].ref_str, cls, sizeof(cls),
                           nm, sizeof(nm), desc, sizeof(desc)) != 0) return -1;
    int wide = 0;
    int kind = cf_desc_kind(desc, &wide, NULL);
    if (kind == CF_T_UNK) kind = CF_T_INT;
    int is_static = (op >= 0x60);
    int is_get = is_static ? (op <= 0x66) : (op <= 0x58);
    uint16_t fr = cf_cp_fieldref(x->cp, cls, nm, desc, 0);
    if (!fr) return -1;
    if (is_static) {
        if (is_get) {
            if (cf_e1(x, JV_GETSTATIC) != 0 || cf_e2(x, fr) != 0) return -1;
            if (cf_store_kind(x, kind, a) != 0) return -1;
            if (a < x->regs) x->types[a] = (uint8_t)kind;
        } else {
            if (cf_load_kind(x, kind, a) != 0) return -1;
            if (cf_e1(x, JV_PUTSTATIC) != 0 || cf_e2(x, fr) != 0) return -1;
        }
        return 0;
    }
    if (is_get) {
        if (cf_load_kind(x, CF_T_OBJ, b) != 0) return -1;
        if (cf_e1(x, JV_GETFIELD) != 0 || cf_e2(x, fr) != 0) return -1;
        if (cf_store_kind(x, kind, a) != 0) return -1;
        if (a < x->regs) x->types[a] = (uint8_t)kind;
    } else {
        if (cf_load_kind(x, CF_T_OBJ, b) != 0) return -1;
        if (cf_load_kind(x, kind, a) != 0) return -1;
        if (cf_e1(x, JV_PUTFIELD) != 0 || cf_e2(x, fr) != 0) return -1;
    }
    return 0;
}

int cf_emit_mem(cf_x *x, const smali_insn_t *ins)
{
    uint8_t op = ins->op;
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    uint32_t c = cf_reg(ins->vC, x->regs, x->ins_count);
    if (op >= 0x44 && op <= 0x4a) return emit_aget(x, op, a, b, c);
    if (op >= 0x4b && op <= 0x51) return emit_aput(x, op, a, b, c);
    if (op >= 0x52 && op <= 0x6d) return emit_field(x, op, a, b);
    return 1;
}
