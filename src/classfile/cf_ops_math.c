#include "cf_internal.h"
#include "cf_jvm.h"

/* JVM arith opcodes indexed by DEX binop offset within a kind group:
 * add, sub, mul, div, rem, and, or, xor, shl, shr, ushr. */
static const uint8_t JVM_INT[11] = {
    0x60, 0x64, 0x68, 0x6c, 0x70, 0x7e, 0x80, 0x82, 0x78, 0x7a, 0x7c
};
static const uint8_t JVM_LONG[11] = {
    0x61, 0x65, 0x69, 0x6d, 0x71, 0x7f, 0x81, 0x83, 0x79, 0x7b, 0x7d
};
static const uint8_t JVM_FLOAT[5] = { 0x62, 0x66, 0x6a, 0x6e, 0x72 };
static const uint8_t JVM_DOUBLE[5] = { 0x63, 0x67, 0x6b, 0x6f, 0x73 };

/* Map a DEX binop opcode (0x90..0xaf) to its JVM opcode, or 0 if unknown. */
static uint8_t binop_jvm(uint8_t op)
{
    if (op >= 0x90 && op <= 0x9a) return JVM_INT[op - 0x90];
    if (op >= 0x9b && op <= 0xa5) return JVM_LONG[op - 0x9b];
    if (op >= 0xa6 && op <= 0xaa) return JVM_FLOAT[op - 0xa6];
    if (op >= 0xab && op <= 0xaf) return JVM_DOUBLE[op - 0xab];
    return 0;
}

static int is_shift(uint8_t op)
{
    if (op >= 0x90 && op <= 0x9a) return op >= 0x98;
    if (op >= 0x9b && op <= 0xa5) return op >= 0xa3;
    return 0;
}

static int emit_unop(cf_x *x, uint8_t op, uint32_t a, uint32_t b)
{
    int src = cf_unop_src_kind(op);
    if (src < 0) return 1;
    if (cf_load_kind(x, src, b) != 0) return -1;
    if (op == 0x7c) { /* not-int: x ^ -1 */
        if (cf_push_int(x, -1) != 0 || cf_e1(x, 0x82) != 0) return -1;
    } else if (op == 0x7e) { /* not-long: x ^ -1L */
        if (cf_push_long(x, -1) != 0 || cf_e1(x, 0x83) != 0) return -1;
    } else if (op == 0x7b) {
        if (cf_e1(x, 0x74) != 0) return -1; /* ineg */
    } else if (op == 0x7d) {
        if (cf_e1(x, 0x75) != 0) return -1; /* lneg */
    } else if (op == 0x7f) {
        if (cf_e1(x, 0x76) != 0) return -1; /* fneg */
    } else if (op == 0x80) {
        if (cf_e1(x, 0x77) != 0) return -1; /* dneg */
    } else {
        if (cf_e1(x, (uint8_t)(op - 0x81 + 0x85)) != 0) return -1;
    }
    int dst = cf_unop_dst_kind(op);
    if (cf_store_kind(x, dst, a) != 0) return -1;
    if (a < x->regs) x->types[a] = (uint8_t)dst;
    return 0;
}

static int emit_binop(cf_x *x, uint8_t op, uint32_t a, uint32_t b, uint32_t c)
{
    int kind = cf_binop_kind(op);
    uint8_t jv = binop_jvm(op);
    if (kind < 0 || !jv) return 1;
    if (cf_load_kind(x, kind, b) != 0) return -1;
    int second = is_shift(op) ? CF_T_INT : kind;
    if (cf_load_kind(x, second, c) != 0) return -1;
    if (cf_e1(x, jv) != 0) return -1;
    if (cf_store_kind(x, kind, a) != 0) return -1;
    if (a < x->regs) x->types[a] = (uint8_t)kind;
    return 0;
}

static int emit_cmp(cf_x *x, uint8_t op, uint32_t a, uint32_t b, uint32_t c)
{
    int kind = (op == 0x2d || op == 0x2e) ? CF_T_FLOAT :
               (op == 0x2f || op == 0x30) ? CF_T_DOUBLE : CF_T_LONG;
    uint8_t jv = op == 0x2d ? JV_FCMPL : op == 0x2e ? JV_FCMPG :
                 op == 0x2f ? JV_DCMPL : op == 0x30 ? JV_DCMPG : JV_LCMP;
    if (cf_load_kind(x, kind, b) != 0) return -1;
    if (cf_load_kind(x, kind, c) != 0) return -1;
    if (cf_e1(x, jv) != 0) return -1;
    if (cf_store_kind(x, CF_T_INT, a) != 0) return -1;
    if (a < x->regs) x->types[a] = CF_T_INT;
    return 0;
}

int cf_emit_math(cf_x *x, const smali_insn_t *ins)
{
    uint8_t op = ins->op;
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    uint32_t c = cf_reg(ins->vC, x->regs, x->ins_count);

    if (op >= 0x2d && op <= 0x31) return emit_cmp(x, op, a, b, c);
    if (op >= 0x7b && op <= 0x8f) return emit_unop(x, op, a, b);
    if (op >= 0x90 && op <= 0xaf) return emit_binop(x, op, a, b, c);
    if (op >= 0xb0 && op <= 0xcf) {
        uint8_t norm;
        if (op <= 0xba) norm = (uint8_t)(0x90 + (op - 0xb0));
        else if (op <= 0xc5) norm = (uint8_t)(0x9b + (op - 0xbb));
        else if (op <= 0xca) norm = (uint8_t)(0xa6 + (op - 0xc6));
        else norm = (uint8_t)(0xab + (op - 0xcb));
        return emit_binop(x, norm, a, a, b);
    }
    if (op >= 0xd0 && op <= 0xd7) { /* binop/lit16 */
        uint8_t norm = (uint8_t)(0x90 + (op - 0xd0));
        if (cf_load_kind(x, CF_T_INT, b) != 0 || cf_push_int(x, (int32_t)ins->lit) != 0) return -1;
        if (cf_e1(x, binop_jvm(norm)) != 0) return -1;
        if (cf_store_kind(x, CF_T_INT, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_INT;
        return 0;
    }
    if (op >= 0xd8 && op <= 0xe2) { /* binop/lit8 */
        uint8_t norm = (uint8_t)(0x90 + (op - 0xd8));
        if (cf_load_kind(x, CF_T_INT, b) != 0 || cf_push_int(x, (int32_t)ins->lit) != 0) return -1;
        if (cf_e1(x, binop_jvm(norm)) != 0) return -1;
        if (cf_store_kind(x, CF_T_INT, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_INT;
        return 0;
    }
    return 1;
}
