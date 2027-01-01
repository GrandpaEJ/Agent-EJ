#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t next_real(const smali_method_def_t *m, uint32_t i)
{
    i++;
    while (i < m->insns_count && m->insns[i].fmt >= 101) i++;
    return i;
}

static uint32_t prev_real(const smali_method_def_t *m, uint32_t i)
{
    while (i > 0) {
        i--;
        if (m->insns[i].fmt < 101) return i;
    }
    return UINT32_MAX;
}

static int32_t lbl_idx(const smali_method_def_t *m, const char *name)
{
    if (!name) return -1;
    for (uint32_t i = 0; i < m->labels_count; i++)
        if (m->labels[i].name && strcmp(m->labels[i].name, name) == 0)
            return (int32_t)m->labels[i].offset;
    return -1;
}

static void transfer_arr(dcm *x, uint32_t i, uint16_t *st)
{
    const smali_insn_t *ins = &x->m->insns[i];
    uint8_t op = ins->op;
    uint32_t R = x->regs, IN = x->ins_count;
    uint32_t a = cf_reg(ins->vA, R, IN), b = cf_reg(ins->vB, R, IN);
    if (op == 0x1f || op == 0x23) {
        st[a] = (ins->ref_str && ins->ref_str[0] == '[')
                    ? (uint16_t)dcpool_get(&x->pool, ins->ref_str) : 0;
        return;
    }
    if (op == 0x22) { st[a] = 0; return; }
    if (op >= 0x07 && op <= 0x09) { st[a] = st[b]; return; }
    if (op == 0x0c) { /* move-result-object */
        st[a] = 0;
        uint32_t p = prev_real(x->m, i);
        if (p == UINT32_MAX) return;
        const smali_insn_t *pi = &x->m->insns[p];
        if ((pi->op >= 0x6e && pi->op <= 0x72) ||
            (pi->op >= 0x74 && pi->op <= 0x78)) {
            char cls[256], nm[256], desc[512];
            if (cf_parse_method_ref(pi->ref_str, cls, sizeof(cls), nm, sizeof(nm),
                                    desc, sizeof(desc)) == 0) {
                const char *rp = strchr(desc, ')');
                if (rp && rp[1] == '[') st[a] = (uint16_t)dcpool_get(&x->pool, rp + 1);
            }
        } else if (pi->op == 0x24 || pi->op == 0x25) {
            if (pi->ref_str && pi->ref_str[0] == '[')
                st[a] = (uint16_t)dcpool_get(&x->pool, pi->ref_str);
        }
        return;
    }
    if (op == 0x46) { /* aget-object */
        uint16_t id = st[b];
        st[a] = 0;
        if (id && id != DC_ARR_TOP) {
            const char *d = dcpool_str(&x->pool, id);
            if (d && d[0] == '[' && d[1] == '[') st[a] = (uint16_t)dcpool_get(&x->pool, d + 1);
        }
        return;
    }
    if (op >= 0x44 && op <= 0x4a) { st[a] = 0; return; }
    if (op >= 0x52 && op <= 0x66) {
        char cls[256], nm[256], desc[512];
        if (cf_parse_field_ref(ins->ref_str, cls, sizeof(cls), nm, sizeof(nm),
                               desc, sizeof(desc)) != 0) return;
        st[a] = desc[0] == '[' ? (uint16_t)dcpool_get(&x->pool, desc) : 0;
        return;
    }
    if (op == 0x0d) { st[a] = 0; return; }
}

static void merge_row(uint16_t *dst, const uint16_t *src, uint32_t R, int *changed)
{
    for (uint32_t r = 0; r < R; r++) {
        uint16_t s = src[r];
        if (s == 0 || dst[r] == s) continue;
        if (dst[r] == 0) { dst[r] = s; *changed = 1; }
        else if (dst[r] != DC_ARR_TOP) { dst[r] = DC_ARR_TOP; *changed = 1; }
    }
}

static void init_params(dcm *x, uint16_t *row)
{
    if (x->regs < x->ins_count) return;
    uint32_t pr = x->regs - x->ins_count;
    if (!x->is_static) pr++;
    const char *p = x->sig ? strchr(x->sig, '(') : NULL;
    if (!p) return;
    p++;
    while (*p && *p != ')') {
        int wide = 0;
        const char *nx = NULL;
        cf_desc_kind(p, &wide, &nx);
        if (p[0] == '[' && pr < x->regs) {
            char d2[512];
            size_t n = (nx && nx > p) ? (size_t)(nx - p) : strlen(p);
            if (n >= sizeof(d2)) n = sizeof(d2) - 1;
            memcpy(d2, p, n);
            d2[n] = '\0';
            row[pr] = (uint16_t)dcpool_get(&x->pool, d2);
        }
        pr += wide ? 2 : 1;
        if (!nx || nx == p) break;
        p = nx;
    }
}

int dc_arrtype_run(dcm *x)
{
    uint32_t n = x->n_ins, R = x->regs;
    x->arr = calloc((size_t)(n ? n : 1) * (R ? R : 1), sizeof(uint16_t));
    if (!x->arr) return -1;
    if (n == 0 || R == 0 || (size_t)n * R > 8u * 1024 * 1024) return 0;
    uint16_t *tmp = malloc(R * sizeof(uint16_t));
    if (!tmp) return -1;
    init_params(x, x->arr);
    uint32_t nc = x->m->catches_count;
    int32_t *cs = nc ? calloc(nc, sizeof(int32_t)) : NULL;
    int32_t *ce = nc ? calloc(nc, sizeof(int32_t)) : NULL;
    int32_t *ch = nc ? calloc(nc, sizeof(int32_t)) : NULL;
    for (uint32_t i = 0; i < nc; i++) {
        cs[i] = lbl_idx(x->m, x->m->catches[i].start_label);
        ce[i] = lbl_idx(x->m, x->m->catches[i].end_label);
        ch[i] = lbl_idx(x->m, x->m->catches[i].handler_label);
    }
    int changed = 1;
    for (int pass = 0; pass < 64 && changed; pass++) {
        changed = 0;
        for (uint32_t i = 0; i < n; i++) {
            const smali_insn_t *ins = &x->m->insns[i];
            if (ins->fmt >= 101) continue;
            uint16_t *row = x->arr + (size_t)i * R;
            memcpy(tmp, row, R * sizeof(uint16_t));
            transfer_arr(x, i, tmp);
            uint8_t op = ins->op;
            if (op >= 0x28 && op <= 0x2a) {
                int32_t t = lbl_idx(x->m, ins->label_target);
                if (t >= 0 && (uint32_t)t < n) merge_row(x->arr + (size_t)t * R, tmp, R, &changed);
            } else if (op >= 0x32 && op <= 0x3d) {
                int32_t t = lbl_idx(x->m, ins->label_target);
                if (t >= 0 && (uint32_t)t < n) merge_row(x->arr + (size_t)t * R, tmp, R, &changed);
                uint32_t ni = next_real(x->m, i);
                if (ni < n) merge_row(x->arr + (size_t)ni * R, tmp, R, &changed);
            } else if (op == 0x2b || op == 0x2c) {
                int32_t pi = lbl_idx(x->m, ins->label_target);
                if (pi >= 0 && (uint32_t)pi < n && x->m->insns[pi].payload_targets) {
                    const smali_insn_t *pl = &x->m->insns[pi];
                    for (uint32_t k = 0; k < pl->payload_targets_count; k++) {
                        int32_t t = lbl_idx(x->m, pl->payload_targets[k]);
                        if (t >= 0 && (uint32_t)t < n)
                            merge_row(x->arr + (size_t)t * R, tmp, R, &changed);
                    }
                }
                uint32_t ni = next_real(x->m, i);
                if (ni < n) merge_row(x->arr + (size_t)ni * R, tmp, R, &changed);
            } else if ((op >= 0x0e && op <= 0x11) || op == 0x27) {
                /* no successors */
            } else {
                uint32_t ni = next_real(x->m, i);
                if (ni < n) merge_row(x->arr + (size_t)ni * R, tmp, R, &changed);
            }
            for (uint32_t c = 0; c < nc; c++) {
                if (cs[c] < 0 || ce[c] < 0 || ch[c] < 0) continue;
                if ((int32_t)i >= cs[c] && (int32_t)i < ce[c] && (uint32_t)ch[c] < n)
                    merge_row(x->arr + (size_t)ch[c] * R, row, R, &changed);
            }
        }
    }
    free(tmp);
    free(cs); free(ce); free(ch);
    return 0;
}
