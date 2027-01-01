#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int32_t dc_label_off(const smali_method_def_t *m, const char *name)
{
    if (!name) return -1;
    for (uint32_t i = 0; i < m->labels_count; i++)
        if (m->labels[i].name && strcmp(m->labels[i].name, name) == 0)
            return (int32_t)m->labels[i].offset;
    return -1;
}

int32_t dc_label_orig(dcm *x, const char *name)
{
    return dc_label_off(x->m, name);
}

int32_t dc_label_real(dcm *x, const char *name)
{
    int32_t o = dc_label_off(x->m, name);
    if (o < 0 || (uint32_t)o > x->n_ins) return -1;
    return x->real_of[o];
}

static void init_param_kinds(dcm *x, uint8_t *t)
{
    x->this_reg = 0xFFFFFFFFu;
    if (x->regs < x->ins_count) return;
    uint32_t pr = x->regs - x->ins_count;
    if (!x->is_static) {
        if (pr < x->regs) t[pr] = CF_T_OBJ;
        x->this_reg = pr;
        pr++;
    }
    const char *p = x->sig ? strchr(x->sig, '(') : NULL;
    if (!p) return;
    p++;
    while (*p && *p != ')') {
        int wide = 0;
        const char *nx = NULL;
        int k = cf_desc_kind(p, &wide, &nx);
        if (pr < x->regs) t[pr] = (uint8_t)(k == CF_T_UNK ? CF_T_OBJ : k);
        pr += wide ? 2 : 1;
        if (!nx || nx == p) break;
        p = nx;
    }
}

static int build_real(dcm *x)
{
    x->real_of = malloc((x->n_ins + 1) * sizeof(int32_t));
    x->orig = malloc((x->n_ins ? x->n_ins : 1) * sizeof(uint32_t));
    if (!x->real_of || !x->orig) return -1;
    uint32_t nr = 0;
    for (uint32_t i = 0; i < x->n_ins; i++) {
        if (x->m->insns[i].fmt >= 101) { x->real_of[i] = -1; continue; }
        x->real_of[i] = (int32_t)nr;
        x->orig[nr++] = i;
    }
    x->real_of[x->n_ins] = (int32_t)nr;
    x->n_real = nr;
    return 0;
}

static int run_kinds(dcm *x)
{
    uint8_t *init = calloc(x->regs ? x->regs : 1, 1);
    if (!init) return -1;
    init_param_kinds(x, init);
    x->cfx.m = x->m;
    x->cfx.regs = x->regs;
    x->cfx.ins_count = x->ins_count;
    x->cfx.types = init;
    int rc = cf_types_run(&x->cfx);
    x->cfx.types = NULL;
    if (rc == 0 && x->cfx.state) {
        x->kind = x->cfx.state;
        x->cfx.state = NULL;
        free(init);
    } else {
        x->kind = init;
    }
    return 0;
}

static void mark_exc(dcm *x)
{
    x->exc_id = calloc(x->n_ins ? x->n_ins : 1, sizeof(int32_t));
    if (!x->exc_id) return;
    for (uint32_t i = 0; i < x->m->catches_count; i++) {
        smali_catch_t *ct = &x->m->catches[i];
        int32_t h = dc_label_off(x->m, ct->handler_label);
        if (h < 0 || (uint32_t)h >= x->n_ins) continue;
        const char *ty = ct->type ? ct->type : "Ljava/lang/Throwable;";
        x->exc_id[h] = dcpool_get(&x->pool, ty);
    }
}

static void mark_leaders(dcm *x, uint8_t *is_l)
{
    uint32_t nr = x->n_real;
    if (nr == 0) return;
    is_l[0] = 1;
    for (uint32_t ri = 0; ri < nr; ri++) {
        const smali_insn_t *ins = &x->m->insns[x->orig[ri]];
        uint8_t op = ins->op;
        if ((op >= 0x28 && op <= 0x2a) || (op >= 0x32 && op <= 0x3d)) {
            int32_t t = dc_label_real(x, ins->label_target);
            if (t >= 0 && (uint32_t)t < nr) is_l[t] = 1;
            if (ri + 1 < nr) is_l[ri + 1] = 1;
        } else if (op == 0x2b || op == 0x2c) {
            int32_t pi = dc_label_orig(x, ins->label_target);
            if (pi >= 0 && (uint32_t)pi < x->n_ins &&
                x->m->insns[pi].fmt >= 101) {
                const smali_insn_t *pl = &x->m->insns[pi];
                for (uint32_t k = 0; k < pl->payload_targets_count; k++) {
                    int32_t t = dc_label_real(x, pl->payload_targets[k]);
                    if (t >= 0 && (uint32_t)t < nr) is_l[t] = 1;
                }
            }
            if (ri + 1 < nr) is_l[ri + 1] = 1;
        } else if ((op >= 0x0e && op <= 0x11) || op == 0x27) {
            if (ri + 1 < nr) is_l[ri + 1] = 1;
        }
    }
    for (uint32_t i = 0; i < x->m->catches_count; i++) {
        smali_catch_t *ct = &x->m->catches[i];
        int32_t s = dc_label_real(x, ct->start_label);
        int32_t e = dc_label_real(x, ct->end_label);
        int32_t h = dc_label_real(x, ct->handler_label);
        if (s >= 0 && (uint32_t)s < nr) is_l[s] = 1;
        if (e >= 0 && (uint32_t)e < nr) is_l[e] = 1;
        if (h >= 0 && (uint32_t)h < nr) is_l[h] = 1;
    }
}

static int build_blocks(dcm *x)
{
    uint32_t nr = x->n_real;
    x->rblock = malloc((nr ? nr : 1) * sizeof(int32_t));
    x->bstart = malloc((nr + 1) * sizeof(uint32_t));
    x->bend = malloc((nr + 1) * sizeof(uint32_t));
    if (!x->rblock || !x->bstart || !x->bend) return -1;
    uint8_t *is_l = calloc(nr ? nr : 1, 1);
    if (!is_l) return -1;
    mark_leaders(x, is_l);
    int nb = 0;
    for (uint32_t r = 0; r < nr; r++) {
        if (!is_l[r]) continue;
        if (nb > 0) x->bend[nb - 1] = r;
        x->bstart[nb] = r;
        nb++;
    }
    if (nb > 0) x->bend[nb - 1] = nr;
    x->nb = nb;
    for (int b = 0; b < nb; b++)
        for (uint32_t r = x->bstart[b]; r < x->bend[b]; r++)
            x->rblock[r] = b;
    free(is_l);
    return 0;
}

int dc_analyze(dcm *x)
{
    if (build_real(x) != 0) return -1;
    if (run_kinds(x) != 0) return -1;
    mark_exc(x);
    x->used = calloc(x->regs ? x->regs : 1, 1);
    if (!x->used) return -1;
    if (dc_arrtype_run(x) != 0) return -1;
    if (build_blocks(x) != 0) return -1;
    return 0;
}

const char *dc_arr_desc(dcm *x, uint32_t raw_insn, uint32_t reg)
{
    if (!x->arr || raw_insn >= x->n_ins || reg >= x->regs) return NULL;
    uint16_t id = x->arr[(size_t)raw_insn * x->regs + reg];
    if (id == 0 || id == DC_ARR_TOP) return NULL;
    return dcpool_str(&x->pool, id);
}

void dc_free_dcm(dcm *x)
{
    free(x->real_of); x->real_of = NULL;
    free(x->orig); x->orig = NULL;
    free(x->kind); x->kind = NULL;
    free(x->arr); x->arr = NULL;
    free(x->exc_id); x->exc_id = NULL;
    free(x->used); x->used = NULL;
    free(x->bstart); x->bstart = NULL;
    free(x->bend); x->bend = NULL;
    free(x->rblock); x->rblock = NULL;
    free(x->cfx.types); x->cfx.types = NULL;
    dcsb_free(&x->body);
    dcsb_free(&x->pre);
    dcsb_free(&x->ctorb);
    dcpool_free(&x->pool);
}
