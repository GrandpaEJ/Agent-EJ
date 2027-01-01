#include "cf_internal.h"
#include "cf_jvm.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

int cf_e1(cf_x *x, uint8_t v) { return cf_buf_u1(&x->code, v); }
int cf_e2(cf_x *x, uint16_t v) { return cf_buf_u2(&x->code, v); }
int cf_e4(cf_x *x, uint32_t v) { return cf_buf_u4(&x->code, v); }

int cf_kind_of(cf_x *x, uint32_t reg)
{
    if (reg >= x->regs) return CF_T_INT;
    int k = x->types[reg];
    return k == CF_T_UNK ? CF_T_INT : k;
}

/* Local load/store opcodes by category. */
static uint8_t load_op(int kind)
{
    switch (kind) {
    case CF_T_FLOAT: return JV_FLOAD;
    case CF_T_LONG: return JV_LLOAD;
    case CF_T_DOUBLE: return JV_DLOAD;
    case CF_T_OBJ: case CF_T_NULL: return JV_ALOAD;
    default: return JV_ILOAD;
    }
}

static uint8_t store_op(int kind)
{
    switch (kind) {
    case CF_T_FLOAT: return JV_FSTORE;
    case CF_T_LONG: return JV_LSTORE;
    case CF_T_DOUBLE: return JV_DSTORE;
    case CF_T_OBJ: case CF_T_NULL: return JV_ASTORE;
    default: return JV_ISTORE;
    }
}

int cf_load_slot(cf_x *x, int kind, uint32_t slot)
{
    uint8_t op = load_op(kind);
    if (slot <= 255) {
        if (cf_e1(x, op) != 0) return -1;
        return cf_e1(x, (uint8_t)slot);
    }
    if (cf_e1(x, JV_WIDE) != 0) return -1;
    if (cf_e1(x, op) != 0) return -1;
    return cf_e2(x, (uint16_t)slot);
}

int cf_store_slot(cf_x *x, int kind, uint32_t slot)
{
    uint8_t op = store_op(kind);
    if (slot <= 255) {
        if (cf_e1(x, op) != 0) return -1;
        return cf_e1(x, (uint8_t)slot);
    }
    if (cf_e1(x, JV_WIDE) != 0) return -1;
    if (cf_e1(x, op) != 0) return -1;
    return cf_e2(x, (uint16_t)slot);
}

int cf_load_kind(cf_x *x, int kind, uint32_t reg)
{
    if (reg >= x->regs) { x->error = 1; return -1; }
    return cf_load_slot(x, kind, (uint32_t)x->slot[reg]);
}

int cf_store_kind(cf_x *x, int kind, uint32_t reg)
{
    if (reg >= x->regs) { x->error = 1; return -1; }
    return cf_store_slot(x, kind, (uint32_t)x->slot[reg]);
}

int cf_ldc(cf_x *x, uint16_t cp_idx)
{
    if (!cp_idx) { x->error = 1; return -1; }
    if (cp_idx <= 255) {
        if (cf_e1(x, JV_LDC) != 0) return -1;
        return cf_e1(x, (uint8_t)cp_idx);
    }
    if (cf_e1(x, JV_LDC_W) != 0) return -1;
    return cf_e2(x, cp_idx);
}

int cf_ldc2(cf_x *x, uint16_t cp_idx)
{
    if (!cp_idx) { x->error = 1; return -1; }
    if (cf_e1(x, JV_LDC2_W) != 0) return -1;
    return cf_e2(x, cp_idx);
}

int cf_fix16_add(cf_x *x, size_t pos, uint32_t target_insn, uint32_t base)
{
    if (x->n_fix16 >= x->cap_fix16) {
        int cap = x->cap_fix16 ? x->cap_fix16 * 2 : 16;
        cf_fix16 *p = realloc(x->fix16, (size_t)cap * sizeof(*p));
        if (!p) { x->error = 1; return -1; }
        x->fix16 = p;
        x->cap_fix16 = cap;
    }
    x->fix16[x->n_fix16++] = (cf_fix16){ pos, target_insn, base };
    return 0;
}

int cf_fix32_add(cf_x *x, size_t pos, uint32_t target_insn, uint32_t base)
{
    if (x->n_fix32 >= x->cap_fix32) {
        int cap = x->cap_fix32 ? x->cap_fix32 * 2 : 16;
        cf_fix32 *p = realloc(x->fix32, (size_t)cap * sizeof(*p));
        if (!p) { x->error = 1; return -1; }
        x->fix32 = p;
        x->cap_fix32 = cap;
    }
    x->fix32[x->n_fix32++] = (cf_fix32){ pos, target_insn, base };
    return 0;
}

int cf_push_int(cf_x *x, int32_t v)
{
    if (v >= -1 && v <= 5)
        return cf_e1(x, (uint8_t)(JV_ICONST_0 + v));
    if (v >= -128 && v <= 127) {
        if (cf_e1(x, JV_BIPUSH) != 0) return -1;
        return cf_e1(x, (uint8_t)(v & 0xFF));
    }
    if (v >= -32768 && v <= 32767) {
        if (cf_e1(x, JV_SIPUSH) != 0) return -1;
        return cf_e2(x, (uint16_t)(v & 0xFFFF));
    }
    return cf_ldc(x, cf_cp_int(x->cp, v));
}

int cf_push_long(cf_x *x, int64_t v)
{
    if (v == 0 || v == 1) return cf_e1(x, (uint8_t)(JV_LCONST_0 + v));
    return cf_ldc2(x, cf_cp_long(x->cp, v));
}

int cf_push_float_bits(cf_x *x, uint32_t bits)
{
    float f;
    memcpy(&f, &bits, sizeof(f));
    if (bits == 0 && (bits >> 31) == 0) return cf_e1(x, JV_FCONST_0);
    (void)f;
    return cf_ldc(x, cf_cp_float_bits(x->cp, bits));
}

int cf_push_double_bits(cf_x *x, uint64_t bits)
{
    if (bits == 0) return cf_e1(x, JV_DCONST_0);
    return cf_ldc2(x, cf_cp_double_bits(x->cp, bits));
}

int cf_label_insn(cf_x *x, const char *name, uint32_t *out)
{
    if (!name) return -1;
    for (uint32_t i = 0; i < x->m->labels_count; i++) {
        if (x->m->labels[i].name && strcmp(x->m->labels[i].name, name) == 0) {
            *out = x->m->labels[i].offset;
            return 0;
        }
    }
    return -1;
}

/* "Lcom/foo/Bar;" -> "com/foo/Bar"; array descriptors stay descriptors. */
int cf_desc_to_internal(const char *desc, char *out, size_t cap)
{
    if (!desc || !desc[0]) return -1;
    if (desc[0] == '[') {
        snprintf(out, cap, "%s", desc);
        return 0;
    }
    if (desc[0] != 'L') return -1;
    size_t n = strlen(desc);
    if (n < 3 || desc[n - 1] != ';') return -1;
    size_t len = n - 2;
    if (len >= cap) len = cap - 1;
    memcpy(out, desc + 1, len);
    out[len] = '\0';
    return 0;
}
