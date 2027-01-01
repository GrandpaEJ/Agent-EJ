#include "cf_internal.h"
#include "cf_jvm.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static uint8_t primitive_atype(const char *desc)
{
    if (!desc) return 10;
    switch (desc[0]) {
    case 'Z': return 4;
    case 'C': return 5;
    case 'F': return 6;
    case 'D': return 7;
    case 'B': return 8;
    case 'S': return 9;
    case 'J': return 11;
    default: return 10;
    }
}

static uint8_t astore_op_for_elem(const char *elem)
{
    switch (elem[0]) {
    case 'Z': case 'B': return 0x54;
    case 'C': return 0x55;
    case 'S': return 0x56;
    case 'J': return 0x50;
    case 'F': return 0x51;
    case 'D': return 0x52;
    case 'L': case '[': return 0x53;
    default: return JV_IASTORE;
    }
}

int cf_emit_new_array(cf_x *x, const char *arr_desc, uint32_t a, uint32_t size_reg)
{
    if (cf_load_kind(x, CF_T_INT, size_reg) != 0) return -1;
    if (!arr_desc || arr_desc[0] != '[') return -1;
    const char *elem = arr_desc + 1;
    if (elem[0] == 'L' || elem[0] == '[') {
        char cls[256];
        if (elem[0] == 'L') {
            if (cf_desc_to_internal(elem, cls, sizeof(cls)) != 0) return -1;
        } else {
            snprintf(cls, sizeof(cls), "%s", elem);
        }
        uint16_t ci = cf_cp_class(x->cp, cls);
        if (!ci || cf_e1(x, JV_ANEWARRAY) != 0 || cf_e2(x, ci) != 0) return -1;
    } else {
        if (cf_e1(x, JV_NEWARRAY) != 0) return -1;
        if (cf_e1(x, primitive_atype(elem)) != 0) return -1;
    }
    if (cf_store_kind(x, CF_T_OBJ, a) != 0) return -1;
    if (a < x->regs) { x->types[a] = CF_T_OBJ; x->arr_elem[a] = (uint8_t)elem[0]; }
    return 0;
}

static int emit_newarray_from_desc(cf_x *x, const char *arr)
{
    const char *elem = arr + 1;
    if (elem[0] == 'L' || elem[0] == '[') {
        char cls[256];
        if (elem[0] == 'L') {
            if (cf_desc_to_internal(elem, cls, sizeof(cls)) != 0) return -1;
        } else {
            snprintf(cls, sizeof(cls), "%s", elem);
        }
        uint16_t ci = cf_cp_class(x->cp, cls);
        if (!ci || cf_e1(x, JV_ANEWARRAY) != 0 || cf_e2(x, ci) != 0) return -1;
    } else {
        if (cf_e1(x, JV_NEWARRAY) != 0) return -1;
        if (cf_e1(x, primitive_atype(elem)) != 0) return -1;
    }
    return 0;
}

int cf_emit_filled(cf_x *x, const smali_insn_t *ins)
{
    const char *arr = ins->ref_str;
    if (!arr || arr[0] != '[') return -1;
    const char *elem = arr + 1;
    uint32_t n = cf_invoke_reg_count(ins);
    int ek = cf_desc_kind(elem, NULL, NULL);
    if (ek == CF_T_UNK) ek = CF_T_INT;
    if (cf_push_int(x, (int32_t)n) != 0) return -1;
    if (emit_newarray_from_desc(x, arr) != 0) return -1;
    uint8_t st = astore_op_for_elem(elem);
    for (uint32_t i = 0; i < n && i < 5; i++) {
        uint32_t r;
        if (cf_invoke_reg_at(ins, i, x->regs, x->ins_count, &r) != 0) break;
        if (cf_e1(x, JV_DUP) != 0 || cf_push_int(x, (int32_t)i) != 0) return -1;
        if (cf_load_kind(x, ek, r) != 0) return -1;
        if (cf_e1(x, st) != 0) return -1;
    }
    return cf_store_slot(x, CF_T_OBJ, x->res_slot);
}

/* fill-array-data: write the inline payload into an array created by new-array. */
int cf_emit_fill_array(cf_x *x, const smali_insn_t *ins, uint32_t a)
{
    uint32_t idx;
    if (a >= x->regs || !x->arr_elem[a]) return 0;
    if (cf_label_insn(x, ins->label_target, &idx) != 0 || idx >= x->m->insns_count)
        return 0;
    const smali_insn_t *p = &x->m->insns[idx];
    if (p->fmt != 103 || !p->payload_data || p->payload_element_width == 0) return 0;
    char elem = (char)x->arr_elem[a];
    uint32_t width = p->payload_element_width;
    uint32_t n = p->payload_data_len / width;
    uint8_t st = astore_op_for_elem(&elem);
    if (cf_load_kind(x, CF_T_OBJ, a) != 0) return -1;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *d = p->payload_data + (size_t)i * width;
        uint64_t uv = 0;
        for (uint32_t b = 0; b < width && b < 8; b++)
            uv |= (uint64_t)d[b] << (8 * b);
        int64_t v = (int64_t)uv;
        if (width == 1 && elem == 'B') v = (int8_t)uv;
        if (width == 2 && elem == 'S') v = (int16_t)uv;
        if (cf_e1(x, JV_DUP) != 0 || cf_push_int(x, (int32_t)i) != 0) return -1;
        if (elem == 'J') {
            if (cf_push_long(x, v) != 0) return -1;
        } else if (elem == 'F') {
            if (cf_push_float_bits(x, (uint32_t)v) != 0) return -1;
        } else if (elem == 'D') {
            if (cf_push_double_bits(x, (uint64_t)v) != 0) return -1;
        } else if (cf_push_int(x, (int32_t)v) != 0) {
            return -1;
        }
        if (cf_e1(x, st) != 0) return -1;
    }
    return cf_e1(x, JV_POP);
}

/* Object, class, array and throw family: opcodes 0x1d..0x27. */
int cf_emit_object(cf_x *x, const smali_insn_t *ins)
{
    uint8_t op = ins->op;
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    char cls[256];
    switch (op) {
    case 0x1d: case 0x1e: /* monitor-enter/exit */
        if (cf_load_kind(x, CF_T_OBJ, a) != 0) return -1;
        return cf_e1(x, op == 0x1d ? JV_MONITORENTER : JV_MONITOREXIT);
    case 0x1f: /* check-cast */
        if (cf_desc_to_internal(ins->ref_str, cls, sizeof(cls)) != 0) return -1;
        if (cf_load_kind(x, CF_T_OBJ, a) != 0) return -1;
        if (cf_e1(x, JV_CHECKCAST) != 0 || cf_e2(x, cf_cp_class(x->cp, cls)) != 0) return -1;
        if (cf_store_kind(x, CF_T_OBJ, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_OBJ;
        return 0;
    case 0x20: /* instance-of */
        if (cf_desc_to_internal(ins->ref_str, cls, sizeof(cls)) != 0) return -1;
        if (cf_load_kind(x, CF_T_OBJ, b) != 0) return -1;
        if (cf_e1(x, JV_INSTANCEOF) != 0 || cf_e2(x, cf_cp_class(x->cp, cls)) != 0) return -1;
        if (cf_store_kind(x, CF_T_INT, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_INT;
        return 0;
    case 0x21: /* array-length */
        if (cf_load_kind(x, CF_T_OBJ, b) != 0) return -1;
        if (cf_e1(x, JV_ARRAYLENGTH) != 0) return -1;
        if (cf_store_kind(x, CF_T_INT, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_INT;
        return 0;
    case 0x22: /* new-instance */
        if (cf_desc_to_internal(ins->ref_str, cls, sizeof(cls)) != 0) return -1;
        if (cf_e1(x, JV_NEW) != 0 || cf_e2(x, cf_cp_class(x->cp, cls)) != 0) return -1;
        if (cf_store_kind(x, CF_T_OBJ, a) != 0) return -1;
        if (a < x->regs) x->types[a] = CF_T_OBJ;
        return 0;
    case 0x23: /* new-array */
        return cf_emit_new_array(x, ins->ref_str, a, b);
    case 0x24: case 0x25: /* filled-new-array */
        return cf_emit_filled(x, ins);
    case 0x26: /* fill-array-data */
        return cf_emit_fill_array(x, ins, a);
    case 0x27: /* throw */
        if (cf_load_kind(x, CF_T_OBJ, a) != 0) return -1;
        return cf_e1(x, JV_ATHROW);
    case 0xfe: case 0xff: /* const-method-handle / const-method-type */
        return 0;
    default:
        return 1;
    }
}
