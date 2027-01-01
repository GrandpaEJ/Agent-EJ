#include "cf_internal.h"
#include "cf_jvm.h"
#include <stdlib.h>
#include <string.h>

static int jump_target(cf_x *x, const char *label, uint32_t *out)
{
    uint32_t t;
    if (cf_label_insn(x, label, &t) != 0) { x->error = 1; return -1; }
    /* a label may point at a payload pseudo instruction; nothing to do */
    *out = t;
    return 0;
}

/* Conditional branch with two register operands. */
static int emit_if2(cf_x *x, const smali_insn_t *ins, uint32_t a, uint32_t b)
{
    uint8_t op = ins->op;
    uint32_t target;
    if (jump_target(x, ins->label_target, &target) != 0) return -1;
    int is_obj = (cf_kind_of(x, a) == CF_T_OBJ || cf_kind_of(x, b) == CF_T_OBJ ||
                  cf_kind_of(x, a) == CF_T_NULL || cf_kind_of(x, b) == CF_T_NULL);
    if (cf_load_kind(x, is_obj ? CF_T_OBJ : CF_T_INT, a) != 0) return -1;
    if (cf_load_kind(x, is_obj ? CF_T_OBJ : CF_T_INT, b) != 0) return -1;
    uint8_t jv;
    if (is_obj) jv = (op == 0x32) ? JV_IF_ACMPEQ : JV_IF_ACMPNE;
    else if (op == 0x32) jv = JV_IF_ICMPEQ;
    else if (op == 0x33) jv = 0xa0;
    else if (op == 0x34) jv = 0xa1;
    else if (op == 0x35) jv = 0xa2;
    else if (op == 0x36) jv = 0xa3;
    else jv = 0xa4;
    uint32_t base = (uint32_t)x->code.len;
    if (cf_e1(x, jv) != 0) return -1;
    size_t pos = x->code.len;
    if (cf_e2(x, 0) != 0) return -1;
    return cf_fix16_add(x, pos, target, base);
}

static int emit_ifz(cf_x *x, const smali_insn_t *ins, uint32_t a)
{
    uint8_t op = ins->op;
    uint32_t target;
    if (jump_target(x, ins->label_target, &target) != 0) return -1;
    int k = cf_kind_of(x, a);
    int is_obj = (k == CF_T_OBJ || k == CF_T_NULL);
    if (cf_load_kind(x, is_obj ? CF_T_OBJ : CF_T_INT, a) != 0) return -1;
    uint8_t jv;
    if (is_obj) jv = (op == 0x38) ? JV_IFNULL : JV_IFNONNULL;
    else jv = (uint8_t)(JV_IFEQ + (op - 0x38));
    uint32_t base = (uint32_t)x->code.len;
    if (cf_e1(x, jv) != 0) return -1;
    size_t pos = x->code.len;
    if (cf_e2(x, 0) != 0) return -1;
    return cf_fix16_add(x, pos, target, base);
}

static int emit_goto(cf_x *x, const smali_insn_t *ins)
{
    uint32_t target;
    if (jump_target(x, ins->label_target, &target) != 0) return -1;
    uint32_t base = (uint32_t)x->code.len;
    if (cf_e1(x, JV_GOTO) != 0) return -1;
    size_t pos = x->code.len;
    if (cf_e2(x, 0) != 0) return -1;
    return cf_fix16_add(x, pos, target, base);
}

/* Find the payload instruction by the label named by a switch. */
static const smali_insn_t *find_payload(cf_x *x, const smali_insn_t *sw)
{
    uint32_t idx;
    if (cf_label_insn(x, sw->label_target, &idx) != 0) return NULL;
    if (idx >= x->m->insns_count) return NULL;
    const smali_insn_t *p = &x->m->insns[idx];
    if (p->fmt == 101 || p->fmt == 102) return p;
    for (uint32_t i = 0; i < x->m->insns_count; i++) {
        if ((x->m->insns[i].fmt == 101 || x->m->insns[i].fmt == 102) &&
            i == idx) return &x->m->insns[i];
    }
    return NULL;
}

static int emit_switch(cf_x *x, const smali_insn_t *ins, uint32_t a)
{
    const smali_insn_t *p = find_payload(x, ins);
    if (!p || p->payload_targets_count == 0) return 1;
    uint32_t n = p->payload_targets_count;
    uint32_t targets[n];
    for (uint32_t i = 0; i < n; i++) {
        if (jump_target(x, p->payload_targets[i], &targets[i]) != 0) return -1;
    }
    uint32_t fallthrough = x->cur + 1;
    while (fallthrough < x->m->insns_count && x->m->insns[fallthrough].fmt >= 101)
        fallthrough++;
    if (cf_load_kind(x, CF_T_INT, a) != 0) return -1;
    uint32_t base = (uint32_t)x->code.len;
    if (p->fmt == 101) { /* packed-switch -> tableswitch */
        int32_t low = (int32_t)p->lit;
        int32_t high = low + (int32_t)n - 1;
        if (cf_e1(x, JV_TABLESWITCH) != 0) return -1;
        while (x->code.len % 4 != 0) if (cf_e1(x, 0) != 0) return -1;
        size_t dpos = x->code.len;
        if (cf_e4(x, 0) != 0 || cf_fix32_add(x, dpos, fallthrough, base) != 0) return -1;
        if (cf_e4(x, (uint32_t)low) != 0 || cf_e4(x, (uint32_t)high) != 0) return -1;
        for (uint32_t i = 0; i < n; i++) {
            size_t pos = x->code.len;
            if (cf_e4(x, 0) != 0 || cf_fix32_add(x, pos, targets[i], base) != 0) return -1;
        }
        return 0;
    }
    /* sparse-switch -> lookupswitch; keys must be sorted ascending */
    uint32_t order[n];
    for (uint32_t i = 0; i < n; i++) order[i] = i;
    for (uint32_t i = 0; i + 1 < n; i++)
        for (uint32_t j = i + 1; j < n; j++)
            if (p->payload_keys[order[j]] < p->payload_keys[order[i]]) {
                uint32_t t = order[i]; order[i] = order[j]; order[j] = t;
            }
    if (cf_e1(x, JV_LOOKUPSWITCH) != 0) return -1;
    while (x->code.len % 4 != 0) if (cf_e1(x, 0) != 0) return -1;
    size_t dpos = x->code.len;
    if (cf_e4(x, 0) != 0 || cf_fix32_add(x, dpos, fallthrough, base) != 0) return -1;
    if (cf_e4(x, n) != 0) return -1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t k = order[i];
        if (cf_e4(x, (uint32_t)p->payload_keys[k]) != 0) return -1;
        size_t pos = x->code.len;
        if (cf_e4(x, 0) != 0 || cf_fix32_add(x, pos, targets[k], base) != 0) return -1;
    }
    return 0;
}

int cf_emit_flow(cf_x *x, const smali_insn_t *ins)
{
    uint8_t op = ins->op;
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    if (op >= 0x28 && op <= 0x2a) return emit_goto(x, ins);
    if (op >= 0x32 && op <= 0x37) return emit_if2(x, ins, a, b);
    if (op >= 0x38 && op <= 0x3d) return emit_ifz(x, ins, a);
    if (op == 0x2b || op == 0x2c) return emit_switch(x, ins, a);
    return 1;
}
