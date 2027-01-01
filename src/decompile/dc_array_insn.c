#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* "new int[len][]" style allocation expression for an array descriptor. */
static void alloc_expr(const char *desc, const char *len, char *out, size_t cap)
{
    const char *p = desc;
    int dims = 0;
    while (*p == '[') { dims++; p++; }
    char base[512];
    dc_jtype(p, base, sizeof(base));
    int pos = snprintf(out, cap, "new %s[%s]", base, len);
    for (int i = 1; i < dims && pos > 0 && (size_t)pos < cap; i++)
        pos += snprintf(out + pos, cap - (size_t)pos, "[]");
}

static uint64_t load_le(const uint8_t *p, int w)
{
    uint64_t v = 0;
    for (int i = 0; i < w && i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static int64_t sext(uint64_t v, int w)
{
    int bits = w * 8;
    if (bits >= 64) return (int64_t)v;
    uint64_t m = 1ULL << (bits - 1);
    return (int64_t)((v ^ m) - m);
}

static void fmt_elem(char e, uint64_t raw, char *out, size_t cap)
{
    switch (e) {
    case 'Z': snprintf(out, cap, "((%llu) != 0)", (unsigned long long)raw); break;
    case 'B': snprintf(out, cap, "((byte) %lld)", (long long)sext(raw, 1)); break;
    case 'S': snprintf(out, cap, "((short) %lld)", (long long)sext(raw, 2)); break;
    case 'C': snprintf(out, cap, "((char) %llu)", (unsigned long long)raw); break;
    case 'F':
        snprintf(out, cap, "Float.intBitsToFloat(0x%08x)", (uint32_t)raw);
        break;
    case 'J': snprintf(out, cap, "0x%016llxL", (unsigned long long)raw); break;
    case 'D':
        snprintf(out, cap, "Double.longBitsToDouble(0x%016llxL)",
                 (unsigned long long)raw);
        break;
    default: snprintf(out, cap, "%d", (int32_t)raw); break;
    }
}

static int emit_new_array(dcm *x, const smali_insn_t *ins)
{
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    const char *desc = ins->ref_str;
    if (!desc || desc[0] != '[') { dc_fail(x, "new-array descriptor"); return -1; }
    char len[600], expr[800], v[32];
    dc_val(x, b, "I", len, sizeof(len));
    alloc_expr(desc, len, expr, sizeof(expr));
    dc_vref(x, a, CF_T_OBJ, v, sizeof(v));
    dcsb_add(&x->body, "    %s = %s;\n", v, expr);
    return 0;
}

static int emit_filled(dcm *x, const smali_insn_t *ins)
{
    const char *desc = ins->ref_str;
    if (!desc || desc[0] != '[') { dc_fail(x, "filled-new-array descriptor"); return -1; }
    uint32_t n = cf_invoke_reg_count(ins);
    if (n > 32) { dc_fail(x, "filled-new-array args"); return -1; }
    const char *elem = desc + 1;
    const char *p = desc;
    int dims = 0;
    while (*p == '[') { dims++; p++; }
    char base[512];
    dc_jtype(p, base, sizeof(base));
    dcsb ex = {0};
    dcsb_add(&ex, "new %s", base);
    for (int i = 0; i < dims; i++) dcsb_add(&ex, "[]");
    dcsb_add(&ex, "{");
    for (uint32_t k = 0; k < n; k++) {
        uint32_t r = 0;
        if (cf_invoke_reg_at(ins, k, x->regs, x->ins_count, &r) != 0) {
            dcsb_free(&ex);
            dc_fail(x, "filled-new-array regs");
            return -1;
        }
        char val[900];
        dc_val(x, r, elem, val, sizeof(val));
        dcsb_add(&ex, "%s%s", k ? ", " : "", val);
    }
    dcsb_add(&ex, "}");
    snprintf(x->pend_expr, sizeof(x->pend_expr), "%s", ex.buf ? ex.buf : "");
    snprintf(x->pend_desc, sizeof(x->pend_desc), "%s", desc);
    x->pend_kind = CF_T_OBJ;
    x->pend_call = 0;
    dcsb_free(&ex);
    return 0;
}

static int emit_fill_data(dcm *x, uint32_t ri, const smali_insn_t *ins)
{
    uint32_t raw = x->orig[ri];
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    const char *desc = dc_arr_desc(x, raw, a);
    int32_t pi = dc_label_orig(x, ins->label_target);
    if (!desc || desc[0] != '[' || pi < 0 || (uint32_t)pi >= x->n_ins) {
        dc_fail(x, "fill-array-data without array type");
        return -1;
    }
    const smali_insn_t *pl = &x->m->insns[pi];
    if (pl->fmt != 103 || !pl->payload_data) { dc_fail(x, "bad array-data payload"); return -1; }
    int w = pl->payload_element_width ? pl->payload_element_width : 1;
    const char *elem = desc + 1;
    char at[512], v[32];
    dc_jtype(desc, at, sizeof(at));
    dc_vref(x, a, CF_T_OBJ, v, sizeof(v));
    uint32_t count = pl->payload_data_len / (uint32_t)w;
    for (uint32_t k = 0; k < count; k++) {
        uint64_t rawv = load_le(pl->payload_data + (size_t)k * (size_t)w, w);
        char val[80];
        fmt_elem(elem[0], rawv, val, sizeof(val));
        dcsb_add(&x->body, "    ((%s) %s)[%u] = %s;\n", at, v, k, val);
    }
    return 0;
}

int dc_array_insn(dcm *x, uint32_t ri)
{
    const smali_insn_t *ins = &x->m->insns[x->orig[ri]];
    switch (ins->op) {
    case 0x23: return emit_new_array(x, ins);
    case 0x24: case 0x25: return emit_filled(x, ins);
    case 0x26: return emit_fill_data(x, ri, ins);
    default: return 1;
    }
}
