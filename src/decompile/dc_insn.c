#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_var(dcm *x, dcsb *b, uint32_t reg, int cfkind, const char *suffix_pre,
                    const char *expr)
{
    char v[32];
    dc_vref(x, reg, cfkind, v, sizeof(v));
    (void)suffix_pre;
    dcsb_add(b, "    %s = %s;\n", v, expr);
}

static int emit_move(dcm *x, uint32_t ri, const smali_insn_t *ins)
{
    uint32_t raw = x->orig[ri];
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    uint8_t op = ins->op;
    int kind = x->kind[(size_t)raw * x->regs + b];
    if (op >= 0x04 && op <= 0x06) {
        kind = kind == CF_T_DOUBLE ? CF_T_DOUBLE : CF_T_LONG;
    } else if (op >= 0x07 && op <= 0x09) {
        if (dc_pendnew_alias(x, b, a) == 0) return 0;
        kind = CF_T_OBJ;
    } else {
        kind = kind == CF_T_FLOAT ? CF_T_FLOAT
             : (kind == CF_T_OBJ || kind == CF_T_NULL) ? CF_T_OBJ : CF_T_INT;
    }
    if (a == b) return 0;
    char d[32], s[32];
    dc_vref(x, a, kind, d, sizeof(d));
    dc_vref(x, b, kind, s, sizeof(s));
    dcsb_add(&x->body, "    %s = %s;\n", d, s);
    return 0;
}

static int emit_const(dcm *x, uint32_t ri, const smali_insn_t *ins)
{
    uint32_t raw = x->orig[ri];
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint8_t op = ins->op;
    int look = cf_lookahead_kind(x->m, raw, a, x->regs, x->ins_count);
    if (op == 0x1a || op == 0x1b) { /* const-string */
        char *s = cf_unquote_smali(ins->ref_str);
        dcsb tmp = {0};
        dc_escape(&tmp, s ? s : "");
        free(s);
        put_var(x, &x->body, a, CF_T_OBJ, "", tmp.buf ? tmp.buf : "\"\"");
        dcsb_free(&tmp);
        return 0;
    }
    if (op >= 0x16 && op <= 0x19) {
        uint64_t bits = (uint64_t)ins->lit;
        if (look == CF_T_DOUBLE) {
            char e[80];
            snprintf(e, sizeof(e), "Double.longBitsToDouble(0x%016llxL)",
                     (unsigned long long)bits);
            put_var(x, &x->body, a, CF_T_DOUBLE, "", e);
        } else {
            char e[80];
            snprintf(e, sizeof(e), "0x%016llxL", (unsigned long long)bits);
            put_var(x, &x->body, a, CF_T_LONG, "", e);
        }
        if (bits == 0) { /* zero is also a valid double/long either way */
            char e[80];
            if (look == CF_T_DOUBLE) {
                snprintf(e, sizeof(e), "0x%016llxL", (unsigned long long)bits);
                put_var(x, &x->body, a, CF_T_LONG, "", e);
            } else {
                snprintf(e, sizeof(e), "Double.longBitsToDouble(0x%016llxL)",
                         (unsigned long long)bits);
                put_var(x, &x->body, a, CF_T_DOUBLE, "", e);
            }
        }
        return 0;
    }
    int32_t v = (int32_t)ins->lit;
    if (look == CF_T_FLOAT) {
        char e[80];
        snprintf(e, sizeof(e), "Float.intBitsToFloat(0x%08x)", (uint32_t)v);
        put_var(x, &x->body, a, CF_T_FLOAT, "", e);
        return 0;
    }
    if (look == CF_T_OBJ && v == 0) {
        put_var(x, &x->body, a, CF_T_OBJ, "", "null");
        put_var(x, &x->body, a, CF_T_INT, "", "0");
        return 0;
    }
    char e[80];
    snprintf(e, sizeof(e), "%d", v);
    put_var(x, &x->body, a, CF_T_INT, "", e);
    if (v == 0) put_var(x, &x->body, a, CF_T_OBJ, "", "null");
    return 0;
}

int dc_emit_insn(dcm *x, uint32_t ri)
{
    uint32_t raw = x->orig[ri];
    const smali_insn_t *ins = &x->m->insns[raw];
    uint8_t op = ins->op;
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);

    if (op == 0x00) return 0; /* nop */
    if (op <= 0x09) return emit_move(x, ri, ins);
    if (op >= 0x0a && op <= 0x0c) return dc_emit_move_result(x, ri);
    if (op == 0x0d) { /* move-exception */
        if (!x->exc_id || !x->exc_id[raw]) {
            dc_fail(x, "move-exception outside a catch handler");
            return -1;
        }
        put_var(x, &x->body, a, CF_T_OBJ, "", "__exc");
        return 0;
    }
    if (op >= 0x12 && op <= 0x1b) return emit_const(x, ri, ins);
    if (op == 0x1c) { /* const-class */
        char t[512], jt[512];
        dc_jtype(ins->ref_str, t, sizeof(t));
        snprintf(jt, sizeof(jt), "%s.class", t);
        put_var(x, &x->body, a, CF_T_OBJ, "", jt);
        return 0;
    }
    if (op == 0x1d || op == 0x1e) {
        char v[32];
        dc_vref(x, a, CF_T_OBJ, v, sizeof(v));
        dcsb_add(&x->body, "    /* %s %s (synchronized block) */\n",
                 op == 0x1d ? "monitor-enter" : "monitor-exit", v);
        return 0;
    }
    if (op == 0x1f) { /* check-cast */
        char v[32], t[512];
        dc_vref(x, a, CF_T_OBJ, v, sizeof(v));
        dc_jtype(ins->ref_str, t, sizeof(t));
        dcsb_add(&x->body, "    %s = ((%s) %s);\n", v, t, v);
        return 0;
    }
    if (op == 0x20) { /* instance-of */
        char s[32], t[512], e[600];
        dc_vref(x, b, CF_T_OBJ, s, sizeof(s));
        dc_jtype(ins->ref_str, t, sizeof(t));
        snprintf(e, sizeof(e), "(%s instanceof %s ? 1 : 0)", s, t);
        put_var(x, &x->body, a, CF_T_INT, "", e);
        return 0;
    }
    if (op == 0x21) { /* array-length */
        char s[32], e[600];
        dc_vref(x, b, CF_T_OBJ, s, sizeof(s));
        snprintf(e, sizeof(e), "java.lang.reflect.Array.getLength(%s)", s);
        put_var(x, &x->body, a, CF_T_INT, "", e);
        return 0;
    }
    if (op == 0x22) { /* new-instance: pending until invoke-direct <init> */
        const char *r = ins->ref_str ? ins->ref_str : "";
        char internal[400];
        size_t n = strlen(r);
        if (n >= 3 && r[0] == 'L' && r[n - 1] == ';') {
            size_t m = n - 2;
            if (m >= sizeof(internal)) m = sizeof(internal) - 1;
            memcpy(internal, r + 1, m);
            internal[m] = '\0';
            if (dc_pendnew_push(x, a, internal) == 0) return 0;
        }
        dc_fail(x, "new-instance parse failed");
        return -1;
    }
    if (op >= 0x23 && op <= 0x26) return dc_array_insn(x, ri);
    if ((op >= 0x2d && op <= 0x31) || (op >= 0x7b && op <= 0x8f) ||
        (op >= 0x90 && op <= 0xe2)) return dc_emit_math(x, ri);
    if (op >= 0x44 && op <= 0x6d) return dc_emit_mem(x, ri);
    if ((op >= 0x6e && op <= 0x72) || (op >= 0x74 && op <= 0x78))
        return dc_emit_call(x, ri);
    dc_fail(x, "unsupported opcode 0x%02x", op);
    return 1;
}
