#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *OPS[11] = {
    "+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", ">>>"
};

static void assign(dcm *x, uint32_t reg, int kind, const char *expr)
{
    char v[32];
    dc_vref(x, reg, kind, v, sizeof(v));
    dcsb_add(&x->body, "    %s = %s;\n", v, expr);
}

static void operand(dcm *x, uint32_t reg, int kind, char *out, size_t cap)
{
    dc_vref(x, reg, kind, out, cap);
}

static int emit_cmp(dcm *x, uint32_t a, uint32_t b, uint32_t c, uint8_t op)
{
    int k = (op == 0x2d || op == 0x2e) ? CF_T_FLOAT
          : (op == 0x2f || op == 0x30) ? CF_T_DOUBLE : CF_T_LONG;
    char vb[32], vc[32], e[256];
    operand(x, b, k, vb, sizeof(vb));
    operand(x, c, k, vc, sizeof(vc));
    int low = (op == 0x2d || op == 0x2f || op == 0x31);
    if (low) /* NaN => -1 */
        snprintf(e, sizeof(e), "((%s > %s) ? 1 : ((%s == %s) ? 0 : -1))", vb, vc, vb, vc);
    else     /* NaN => 1 */
        snprintf(e, sizeof(e), "((%s < %s) ? -1 : ((%s == %s) ? 0 : 1))", vb, vc, vb, vc);
    assign(x, a, CF_T_INT, e);
    return 0;
}

static int emit_unop(dcm *x, uint32_t a, uint32_t b, uint8_t op)
{
    int sk = cf_unop_src_kind(op);
    int dk = cf_unop_dst_kind(op);
    if (sk < 0 || dk < 0) { dc_fail(x, "unop 0x%02x", op); return 1; }
    char vb[32], e[128];
    operand(x, b, sk, vb, sizeof(vb));
    if (op == 0x7b) snprintf(e, sizeof(e), "(-%s)", vb);
    else if (op == 0x7c) snprintf(e, sizeof(e), "(~%s)", vb);
    else if (op == 0x7d) snprintf(e, sizeof(e), "(-%s)", vb);
    else if (op == 0x7e) snprintf(e, sizeof(e), "(~%s)", vb);
    else if (op == 0x7f) snprintf(e, sizeof(e), "(-%s)", vb);
    else if (op == 0x80) snprintf(e, sizeof(e), "(-%s)", vb);
    else if (op == 0x8d) snprintf(e, sizeof(e), "((byte) %s)", vb);
    else if (op == 0x8e) snprintf(e, sizeof(e), "((char) %s)", vb);
    else if (op == 0x8f) snprintf(e, sizeof(e), "((short) %s)", vb);
    else {
        /* numeric conversion */
        const char *t = dk == CF_T_LONG ? "long" : dk == CF_T_FLOAT ? "float"
                      : dk == CF_T_DOUBLE ? "double" : "int";
        snprintf(e, sizeof(e), "((%s) %s)", t, vb);
    }
    assign(x, a, dk, e);
    return 0;
}

static int emit_binop(dcm *x, uint32_t a, uint32_t b, uint32_t c, uint8_t op)
{
    int k = cf_binop_kind(op);
    if (k < 0) { dc_fail(x, "binop 0x%02x", op); return 1; }
    int idx;
    if (op >= 0x90 && op <= 0x9a) idx = op - 0x90;
    else if (op >= 0x9b && op <= 0xa5) idx = op - 0x9b;
    else if (op >= 0xa6 && op <= 0xaa) idx = op - 0xa6;
    else idx = op - 0xab;
    int is_shift = idx >= 8 && (k == CF_T_INT || k == CF_T_LONG);
    char vb[32], vc[32], e[160];
    operand(x, b, k, vb, sizeof(vb));
    operand(x, c, is_shift ? CF_T_INT : k, vc, sizeof(vc));
    snprintf(e, sizeof(e), "(%s %s %s)", vb, OPS[idx], vc);
    assign(x, a, k, e);
    return 0;
}

static int emit_lit(dcm *x, uint32_t a, uint32_t b, int32_t lit, uint8_t base)
{
    int idx = base;
    int is_shift = idx >= 8;
    char vb[32], e[160];
    operand(x, b, CF_T_INT, vb, sizeof(vb));
    if (idx == 1) snprintf(e, sizeof(e), "(%d - %s)", lit, vb);
    else if (is_shift) snprintf(e, sizeof(e), "(%s %s %d)", vb, OPS[idx], lit);
    else snprintf(e, sizeof(e), "(%s %s %d)", vb, OPS[idx], lit);
    assign(x, a, CF_T_INT, e);
    return 0;
}

int dc_emit_math(dcm *x, uint32_t ri)
{
    const smali_insn_t *ins = &x->m->insns[x->orig[ri]];
    uint8_t op = ins->op;
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    uint32_t c = cf_reg(ins->vC, x->regs, x->ins_count);
    if (op >= 0x2d && op <= 0x31) return emit_cmp(x, a, b, c, op);
    if (op >= 0x7b && op <= 0x8f) return emit_unop(x, a, b, op);
    if (op >= 0x90 && op <= 0xaf) return emit_binop(x, a, b, c, op);
    if (op >= 0xb0 && op <= 0xcf) {
        uint8_t norm;
        if (op <= 0xba) norm = (uint8_t)(0x90 + (op - 0xb0));
        else if (op <= 0xc5) norm = (uint8_t)(0x9b + (op - 0xbb));
        else if (op <= 0xca) norm = (uint8_t)(0xa6 + (op - 0xc6));
        else norm = (uint8_t)(0xab + (op - 0xcb));
        return emit_binop(x, a, a, b, norm);
    }
    if (op >= 0xd0 && op <= 0xd7)
        return emit_lit(x, a, b, (int32_t)ins->lit, (int)(op - 0xd0));
    if (op >= 0xd8 && op <= 0xe2)
        return emit_lit(x, a, b, (int32_t)ins->lit, (int)(op - 0xd8));
    return 1;
}
