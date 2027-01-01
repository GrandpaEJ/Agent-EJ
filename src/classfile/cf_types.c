#include "cf_internal.h"
#include <string.h>
#include <stdlib.h>

/* Kind required by an invoke for register `reg`, or -1. */
static int invoke_use_kind(const smali_insn_t *ins, uint32_t reg, uint32_t regs,
                           uint32_t ins_count, const char *desc, int is_static)
{
    uint32_t pos = 0, r;
    if (!is_static) {
        if (cf_invoke_reg_at(ins, pos, regs, ins_count, &r) == 0 && r == reg) return CF_T_OBJ;
        pos++;
    }
    const char *p = strchr(desc, '(');
    if (!p) return -1;
    p++;
    while (*p && *p != ')') {
        int wide = 0;
        const char *nx = NULL;
        int k = cf_desc_kind(p, &wide, &nx);
        if (cf_invoke_reg_at(ins, pos, regs, ins_count, &r) == 0 && r == reg) return k;
        if (wide && cf_invoke_reg_at(ins, pos + 1, regs, ins_count, &r) == 0 && r == reg) return k;
        pos += wide ? 2 : 1;
        if (!nx || nx == p) break;
        p = nx;
    }
    return -1;
}

/* Element type of a filled-new-array reference ("[I", "[Ljava/lang/String;"). */
static int array_elem_kind(const char *ref)
{
    if (!ref || ref[0] != '[') return CF_T_UNK;
    int k = cf_desc_kind(ref + 1, NULL, NULL);
    return k == CF_T_UNK ? CF_T_INT : k;
}

int cf_insn_use_kind(const smali_insn_t *ins, uint32_t reg, uint32_t regs,
                     uint32_t ins_count, const char *method_sig, int *is_write)
{
    if (is_write) *is_write = 0;
    if (!ins) return -1;
    uint8_t op = ins->op;
    uint32_t a = cf_reg(ins->vA, regs, ins_count);
    uint32_t b = cf_reg(ins->vB, regs, ins_count);
    uint32_t c = cf_reg(ins->vC, regs, ins_count);
    int wide_hint = 0;
    char cls[256], nm[256], desc[512];
    char *istr = ins->ref_str;

    if (ins->fmt >= 101) return -1; /* payload pseudo-instructions */
    if (op <= 0x09 && op != 0x00) { /* move family */
        if (is_write && reg == a) *is_write = 1;
        if (reg == b) return op == 0x01 ? CF_T_INT : op == 0x07 ? CF_T_OBJ : CF_T_UNK;
        return -1;
    }
    if (op >= 0x0a && op <= 0x0d) {
        if (is_write && reg == a) *is_write = 1;
        return -1;
    }
    if (op >= 0x0e && op <= 0x11) {
        if (reg != a) return -1;
        if (op == 0x11) return CF_T_OBJ;
        if (op == 0x0f || op == 0x10) return cf_sig_ret_kind(method_sig, NULL);
        return CF_T_UNK;
    }
    if (op >= 0x12 && op <= 0x1c) {
        if (is_write && reg == a) *is_write = 1;
        return -1;
    }
    if (op == 0x1d || op == 0x1e) return reg == a ? CF_T_OBJ : -1;
    if (op == 0x1f) { if (reg == a) { if (is_write) *is_write = 1; return CF_T_OBJ; } return -1; }
    if (op == 0x20) {
        if (is_write && reg == a) *is_write = 1;
        return reg == b ? CF_T_OBJ : -1;
    }
    if (op == 0x21) {
        if (is_write && reg == a) *is_write = 1;
        return reg == b ? CF_T_OBJ : -1;
    }
    if (op == 0x22) { if (is_write && reg == a) *is_write = 1; return -1; }
    if (op == 0x23) {
        if (is_write && reg == a) *is_write = 1;
        return reg == b ? CF_T_INT : -1;
    }
    if (op == 0x24 || op == 0x25) {
        int ek = array_elem_kind(ins->ref_str);
        uint32_t n = cf_invoke_reg_count(ins);
        for (uint32_t i = 0; i < n && i < 5; i++) {
            uint32_t r;
            if (cf_invoke_reg_at(ins, i, regs, ins_count, &r) == 0 && r == reg) return ek;
        }
        return -1;
    }
    if (op == 0x26 || op == 0x27) return reg == a ? CF_T_OBJ : -1;
    if (op >= 0x28 && op <= 0x2a) return -1;
    if (op >= 0x2d && op <= 0x31) {
        int ck = (op == 0x2d || op == 0x2e) ? CF_T_FLOAT :
                 (op == 0x2f || op == 0x30) ? CF_T_DOUBLE : CF_T_LONG;
        if (reg == b || reg == c) return ck;
        if (reg == a) { if (is_write) *is_write = 1; return -1; }
        return -1;
    }
    if (op >= 0x32 && op <= 0x3d) return reg == a || reg == b ? CF_T_UNK : -1;
    if (op >= 0x44 && op <= 0x4a) { /* aget */
        if (reg == a) { if (is_write) *is_write = 1; }
        if (reg == b) return CF_T_OBJ;
        if (reg == c) return CF_T_INT;
        return -1;
    }
    if (op >= 0x4b && op <= 0x51) { /* aput */
        if (reg == b) return CF_T_OBJ;
        if (reg == c) return CF_T_INT;
        if (reg == a) {
            if (op == 0x4d) return CF_T_OBJ;
            if (op == 0x4c) return CF_T_UNK;
            return CF_T_INT;
        }
        return -1;
    }
    if (op >= 0x52 && op <= 0x6d) {
        if (cf_parse_field_ref(istr, cls, sizeof(cls), nm, sizeof(nm), desc, sizeof(desc)) != 0)
            return -1;
        int fk = cf_desc_kind(desc, &wide_hint, NULL);
        if (op >= 0x52 && op <= 0x58) { /* iget */
            if (reg == a) { if (is_write) *is_write = 1; return -1; }
            if (reg == b) return CF_T_OBJ;
            return -1;
        }
        if (op >= 0x59 && op <= 0x5f) { /* iput */
            if (reg == b) return CF_T_OBJ;
            if (reg == a) return fk;
            return -1;
        }
        if (reg == a) { /* sget / sput */
            if (op <= 0x66) { *is_write = 1; return -1; }
            return fk;
        }
        return -1;
    }
    if (op >= 0x6e && op <= 0x72) {
        if (cf_parse_method_ref(istr, cls, sizeof(cls), nm, sizeof(nm), desc, sizeof(desc)) != 0)
            return -1;
        return invoke_use_kind(ins, reg, regs, ins_count, desc, op == 0x71);
    }
    if (op >= 0x74 && op <= 0x78) {
        if (cf_parse_method_ref(istr, cls, sizeof(cls), nm, sizeof(nm), desc, sizeof(desc)) != 0)
            return -1;
        return invoke_use_kind(ins, reg, regs, ins_count, desc, op == 0x77);
    }
    if (op >= 0x7b && op <= 0x8f) {
        if (reg == a) { if (is_write) *is_write = 1; return cf_unop_src_kind(op); }
        return reg == b ? cf_unop_src_kind(op) : -1;
    }
    if (op >= 0x90 && op <= 0xcf) {
        int k = cf_binop_kind(op);
        if (op <= 0xaf) {
            if (reg == a) { if (is_write) *is_write = 1; }
            return (reg == a || reg == b || reg == c) ? k : -1;
        }
        if (reg == a) { if (is_write) *is_write = 1; return k; }
        return reg == b ? k : -1;
    }
    if (op >= 0xd0 && op <= 0xe2) {
        if (reg == a) { if (is_write) *is_write = 1; return CF_T_INT; }
        return reg == b ? CF_T_INT : -1;
    }
    if (op == 0xfe || op == 0xff) { if (reg == a) { if (is_write) *is_write = 1; } return -1; }
    return -1;
}

static int lookahead_rec(const smali_method_def_t *m, uint32_t from, uint32_t reg,
                         uint32_t regs, uint32_t ins_count, int depth)
{
    if (depth > 8) return 0;
    uint32_t i = from + 1;
    for (int steps = 0; i < m->insns_count && steps < 128; steps++) {
        const smali_insn_t *ins = &m->insns[i];
        /* Follow unconditional jumps so a branch skipped over does not look
         * like a redefinition on the live path. */
        if (ins->op >= 0x28 && ins->op <= 0x2a && ins->label_target) {
            uint32_t t = i;
            for (uint32_t li = 0; li < m->labels_count; li++)
                if (m->labels[li].name && strcmp(m->labels[li].name, ins->label_target) == 0) {
                    t = m->labels[li].offset;
                    break;
                }
            if (t == i) return 0;
            i = t;
            continue;
        }
        /* Propagate through register moves: move vD, vR -> follow vD. */
        if (ins->op >= 0x01 && ins->op <= 0x09) {
            uint32_t a = cf_reg(ins->vA, regs, ins_count);
            uint32_t b = cf_reg(ins->vB, regs, ins_count);
            if (b == reg) {
                if (ins->op == 0x07 || ins->op == 0x08 || ins->op == 0x09) return CF_T_OBJ;
                return lookahead_rec(m, i, a, regs, ins_count, depth + 1);
            }
            if (a == reg) return 0;
            i++;
            continue;
        }
        int is_write = 0;
        int k = cf_insn_use_kind(ins, reg, regs, ins_count, m->signature, &is_write);
        if (k > 0) return k;
        if (is_write) return 0;
        i++;
    }
    return 0;
}

int cf_lookahead_kind(const smali_method_def_t *m, uint32_t from, uint32_t reg,
                      uint32_t regs, uint32_t ins_count)
{
    return lookahead_rec(m, from, reg, regs, ins_count, 0);
}
