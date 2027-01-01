#include "cf_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Per-instruction register kind inference over the smali instruction graph.
 * DEX reuses registers across types, so a linear scan is wrong at branch
 * merges; this forward dataflow keeps one kind per (instruction, register). */
static uint32_t label_idx(const smali_method_def_t *m, const char *name)
{
    if (!name) return UINT32_MAX;
    for (uint32_t i = 0; i < m->labels_count; i++)
        if (m->labels[i].name && strcmp(m->labels[i].name, name) == 0)
            return m->labels[i].offset;
    return UINT32_MAX;
}

static int field_kind(const smali_insn_t *ins)
{
    char cls[128], nm[128], desc[256];
    if (cf_parse_field_ref(ins->ref_str, cls, sizeof(cls), nm, sizeof(nm), desc, sizeof(desc)) != 0)
        return CF_T_UNK;
    int k = cf_desc_kind(desc, NULL, NULL);
    return k == CF_T_UNK ? CF_T_INT : k;
}

static void transfer(cf_x *x, uint32_t idx, const smali_insn_t *ins, uint8_t *st)
{
    uint8_t op = ins->op;
    uint32_t R = x->regs, I = x->ins_count;
    uint32_t a = cf_reg(ins->vA, R, I), b = cf_reg(ins->vB, R, I);
    if (op == 0x00) return;
    if (op >= 0x01 && op <= 0x03) {
        int k = (b < R) ? st[b] : CF_T_INT;
        if (a < R) st[a] = (uint8_t)(k == CF_T_UNK ? CF_T_INT : k);
        return;
    }
    if (op >= 0x04 && op <= 0x06) {
        int k = cf_lookahead_kind(x->m, idx, a, R, I);
        if (a < R) st[a] = (uint8_t)(k == CF_T_DOUBLE ? CF_T_DOUBLE : CF_T_LONG);
        return;
    }
    if (op >= 0x07 && op <= 0x09) { if (a < R) st[a] = CF_T_OBJ; return; }
    if (op == 0x0a) { if (a < R) st[a] = CF_T_INT; return; }
    if (op == 0x0b) {
        int k = cf_lookahead_kind(x->m, idx, a, R, I);
        if (a < R) st[a] = (uint8_t)(k == CF_T_DOUBLE ? CF_T_DOUBLE : CF_T_LONG);
        return;
    }
    if (op == 0x0c || op == 0x0d) { if (a < R) st[a] = CF_T_OBJ; return; }
    if (op >= 0x0e && op <= 0x11) return;
    if (op >= 0x12 && op <= 0x15) {
        int k = cf_lookahead_kind(x->m, idx, a, R, I);
        uint8_t kind = CF_T_INT;
        if (ins->lit == 0 && k == CF_T_OBJ) kind = CF_T_NULL;
        else if (k == CF_T_FLOAT) kind = CF_T_FLOAT;
        if (a < R) st[a] = kind;
        return;
    }
    if (op >= 0x16 && op <= 0x19) {
        int k = cf_lookahead_kind(x->m, idx, a, R, I);
        if (a < R) st[a] = (uint8_t)(k == CF_T_DOUBLE ? CF_T_DOUBLE : CF_T_LONG);
        return;
    }
    if (op == 0x1a || op == 0x1b || op == 0x1c) { if (a < R) st[a] = CF_T_OBJ; return; }
    if (op == 0x1d || op == 0x1e) return;
    if (op == 0x1f) { if (a < R) st[a] = CF_T_OBJ; return; }
    if (op == 0x20 || op == 0x21) { if (a < R) st[a] = CF_T_INT; return; }
    if (op == 0x22 || op == 0x23) { if (a < R) st[a] = CF_T_OBJ; return; }
    if (op >= 0x24 && op <= 0x2c) return;
    if (op >= 0x2d && op <= 0x31) { if (a < R) st[a] = CF_T_INT; return; }
    if (op >= 0x32 && op <= 0x3d) return;
    if (op >= 0x44 && op <= 0x4a) {
        uint8_t kind = CF_T_INT;
        if (op == 0x46) kind = CF_T_OBJ;
        else if (op == 0x45) {
            int k = cf_lookahead_kind(x->m, idx, a, R, I);
            kind = (uint8_t)(k == CF_T_DOUBLE ? CF_T_DOUBLE : CF_T_LONG);
        }
        if (a < R) st[a] = kind;
        return;
    }
    if (op >= 0x4b && op <= 0x51) return;
    if (op >= 0x52 && op <= 0x58) {
        int k = field_kind(ins);
        if (a < R) st[a] = (uint8_t)(k == CF_T_UNK ? CF_T_INT : k);
        return;
    }
    if (op >= 0x59 && op <= 0x6d) {
        if (op >= 0x60 && op <= 0x66) {
            int k = field_kind(ins);
            if (a < R) st[a] = (uint8_t)(k == CF_T_UNK ? CF_T_INT : k);
        }
        return;
    }
    if ((op >= 0x6e && op <= 0x72) || (op >= 0x74 && op <= 0x78)) {
        /* result lands in the temp slot; the following move-result assigns it */
        return;
    }
    if (op >= 0x7b && op <= 0x8f) {
        int k = cf_unop_dst_kind(op);
        if (a < R && k >= 0) st[a] = (uint8_t)k;
        return;
    }
    if ((op >= 0x90 && op <= 0xaf) || (op >= 0xb0 && op <= 0xcf)) {
        int k = cf_binop_kind(op);
        if (a < R && k >= 0) st[a] = (uint8_t)k;
        return;
    }
    if (op >= 0xd0 && op <= 0xe2) { if (a < R) st[a] = CF_T_INT; return; }
    if (op >= 0xfa) return;
}

static void merge_row(uint8_t *dst, const uint8_t *src, uint32_t R, int *changed)
{
    for (uint32_t r = 0; r < R; r++) {
        uint8_t s = src[r];
        if (s == CF_T_UNK) continue;
        if (dst[r] == s) continue;
        if (dst[r] == CF_T_UNK) { dst[r] = s; *changed = 1; }
        else if (s == CF_T_NULL && dst[r] == CF_T_OBJ) { /* keep OBJ */ }
        else if (dst[r] == CF_T_NULL && s == CF_T_OBJ) { dst[r] = CF_T_OBJ; *changed = 1; }
    }
}

int cf_types_run(cf_x *x)
{
    smali_method_def_t *m = x->m;
    uint32_t n = m->insns_count, R = x->regs;
    if (n == 0 || R == 0) return 0;
    if ((size_t)n * R > 8u * 1024 * 1024) return 0; /* too large: linear fallback */
    uint8_t *st = calloc((size_t)n * R, 1);
    uint8_t *tmp = malloc(R);
    if (!st || !tmp) { free(st); free(tmp); return -1; }
    memcpy(st, x->types, R); /* entry row = parameter kinds from build_slots */

    /* try ranges in instruction indices (label offsets) */
    uint32_t nc = m->catches_count;
    uint32_t *cs = nc ? malloc(nc * sizeof(uint32_t)) : NULL;
    uint32_t *ce = nc ? malloc(nc * sizeof(uint32_t)) : NULL;
    uint32_t *ch = nc ? malloc(nc * sizeof(uint32_t)) : NULL;
    for (uint32_t i = 0; i < nc; i++) {
        cs[i] = label_idx(m, m->catches[i].start_label);
        ce[i] = label_idx(m, m->catches[i].end_label);
        ch[i] = label_idx(m, m->catches[i].handler_label);
    }

    int changed = 1;
    for (int pass = 0; pass < 64 && changed; pass++) {
        changed = 0;
        for (uint32_t i = 0; i < n; i++) {
            const smali_insn_t *ins = &m->insns[i];
            if (ins->fmt >= 101) continue;
            const uint8_t *row = st + (size_t)i * R;
            memcpy(tmp, row, R);
            transfer(x, i, ins, tmp);

            uint8_t op = ins->op;
            int term = (op >= 0x0e && op <= 0x11) || op == 0x27 || (op >= 0x28 && op <= 0x2a);
            if (op >= 0x28 && op <= 0x2a) {
                uint32_t t = label_idx(m, ins->label_target);
                if (t < n) merge_row(st + (size_t)t * R, tmp, R, &changed);
            } else if ((op >= 0x32 && op <= 0x3d)) {
                uint32_t t = label_idx(m, ins->label_target);
                if (t < n) merge_row(st + (size_t)t * R, tmp, R, &changed);
                if (i + 1 < n) merge_row(st + (size_t)(i + 1) * R, tmp, R, &changed);
            } else if (op == 0x2b || op == 0x2c) {
                uint32_t pi = label_idx(m, ins->label_target);
                if (pi < n && m->insns[pi].payload_targets) {
                    for (uint32_t k = 0; k < m->insns[pi].payload_targets_count; k++) {
                        uint32_t t = label_idx(m, m->insns[pi].payload_targets[k]);
                        if (t < n) merge_row(st + (size_t)t * R, tmp, R, &changed);
                    }
                }
                uint32_t ft = i + 1;
                while (ft < n && m->insns[ft].fmt >= 101) ft++;
                if (ft < n) merge_row(st + (size_t)ft * R, tmp, R, &changed);
            } else if (!term) {
                uint32_t ni = i + 1;
                while (ni < n && m->insns[ni].fmt >= 101) ni++;
                if (ni < n) merge_row(st + (size_t)ni * R, tmp, R, &changed);
            }
            for (uint32_t c = 0; c < nc; c++) {
                if (cs[c] == UINT32_MAX || ce[c] == UINT32_MAX || ch[c] >= n) continue;
                if (i >= cs[c] && i < ce[c]) {
                    /* inside the guarded range: handler may start with this state */
                    if (op == 0x0d) continue;
                    merge_row(st + (size_t)ch[c] * R, row, R, &changed);
                }
            }
        }
    }
    free(tmp);
    free(cs); free(ce); free(ch);
    x->state = st;
    return 0;
}
