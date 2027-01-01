#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int is_term(uint8_t op)
{
    return (op >= 0x28 && op <= 0x2a) || (op >= 0x32 && op <= 0x3d) ||
           op == 0x2b || op == 0x2c || (op >= 0x0e && op <= 0x11) || op == 0x27;
}

int dc_is_branch(uint8_t op)
{
    return (op >= 0x28 && op <= 0x2a) || (op >= 0x32 && op <= 0x3d) ||
           op == 0x2b || op == 0x2c;
}

static int block_of_real(dcm *x, int32_t r)
{
    if (r < 0 || (uint32_t)r >= x->n_real) return -1;
    return x->rblock[r];
}

static void emit_cond_if2(dcm *x, const smali_insn_t *ins, uint32_t raw,
                          char *out, size_t cap)
{
    static const char *OPS[6] = { "==", "!=", "<", ">=", ">", "<=" };
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    uint32_t b = cf_reg(ins->vB, x->regs, x->ins_count);
    int ka = x->kind[(size_t)raw * x->regs + a];
    int kb = x->kind[(size_t)raw * x->regs + b];
    int obj = (ka == CF_T_OBJ || ka == CF_T_NULL || kb == CF_T_OBJ || kb == CF_T_NULL);
    char va[32], vb[32];
    if (obj) {
        dc_vref(x, a, CF_T_OBJ, va, sizeof(va));
        dc_vref(x, b, CF_T_OBJ, vb, sizeof(vb));
    } else {
        dc_vref(x, a, CF_T_INT, va, sizeof(va));
        dc_vref(x, b, CF_T_INT, vb, sizeof(vb));
    }
    snprintf(out, cap, "(%s %s %s)", va, OPS[ins->op - 0x32], vb);
}

static void emit_cond_ifz(dcm *x, const smali_insn_t *ins, uint32_t raw,
                          char *out, size_t cap)
{
    static const char *OPS[6] = { "==", "!=", "<", ">=", ">", "<=" };
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    int k = x->kind[(size_t)raw * x->regs + a];
    int obj = (k == CF_T_OBJ || k == CF_T_NULL);
    const char *op = OPS[ins->op - 0x38];
    if (obj) {
        char va[32];
        dc_vref(x, a, CF_T_OBJ, va, sizeof(va));
        if (ins->op == 0x38) snprintf(out, cap, "(%s == null)", va);
        else if (ins->op == 0x39) snprintf(out, cap, "(%s != null)", va);
        else snprintf(out, cap, "(%s %s null)", va, op);
    } else {
        char va[32];
        dc_vref(x, a, CF_T_INT, va, sizeof(va));
        snprintf(out, cap, "(%s %s 0)", va, op);
    }
}

static int emit_switch(dcm *x, uint32_t b, const smali_insn_t *ins)
{
    uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
    int32_t pi = dc_label_orig(x, ins->label_target);
    int fb = (b + 1 < (uint32_t)x->nb) ? (int)b + 1 : -1;
    if (pi < 0 || (uint32_t)pi >= x->n_ins || x->m->insns[pi].fmt < 101) {
        dc_fail(x, "switch payload missing");
        return -1;
    }
    const smali_insn_t *pl = &x->m->insns[pi];
    char va[32];
    dc_vref(x, a, CF_T_INT, va, sizeof(va));
    dcsb_add(&x->body, "    switch (%s) {\n", va);
    int32_t seen[256];
    int nseen = 0;
    for (uint32_t k = 0; k < pl->payload_targets_count; k++) {
        int32_t key = (ins->op == 0x2b) ? (int32_t)pl->lit + (int32_t)k
                                        : (pl->payload_keys ? pl->payload_keys[k] : 0);
        int dup = 0;
        for (int s = 0; s < nseen; s++) if (seen[s] == key) dup = 1;
        if (dup) continue;
        if (nseen < 256) seen[nseen++] = key;
        int tb = block_of_real(x, dc_label_real(x, pl->payload_targets[k]));
        if (tb < 0) { dc_fail(x, "switch target missing"); return -1; }
        dcsb_add(&x->body, "        case %d: __state = %d; break;\n", key, tb);
    }
    if (fb >= 0) dcsb_add(&x->body, "        default: __state = %d; break;\n", fb);
    else dcsb_add(&x->body, "        default: throw new RuntimeException(\"bad state\");\n");
    dcsb_add(&x->body, "    }\n    break;\n");
    return 0;
}

int dc_emit_term(dcm *x, uint32_t b, uint32_t ri)
{
    const smali_insn_t *ins = &x->m->insns[x->orig[ri]];
    uint32_t raw = x->orig[ri];
    uint8_t op = ins->op;
    if (op >= 0x28 && op <= 0x2a) {
        int tb = block_of_real(x, dc_label_real(x, ins->label_target));
        if (tb < 0) { dc_fail(x, "goto target missing"); return -1; }
        dcsb_add(&x->body, "    __state = %d; break;\n", tb);
        return 0;
    }
    if (op >= 0x32 && op <= 0x3d) {
        char cond[256];
        if (op <= 0x37) emit_cond_if2(x, ins, raw, cond, sizeof(cond));
        else emit_cond_ifz(x, ins, raw, cond, sizeof(cond));
        int tb = block_of_real(x, dc_label_real(x, ins->label_target));
        int fb = (b + 1 < (uint32_t)x->nb) ? (int)b + 1 : -1;
        if (tb < 0) { dc_fail(x, "if target missing"); return -1; }
        if (fb < 0)
            dcsb_add(&x->body, "    if (%s) { __state = %d; } else { throw new RuntimeException(\"fell off end\"); } break;\n",
                     cond, tb);
        else
            dcsb_add(&x->body, "    if (%s) { __state = %d; } else { __state = %d; } break;\n",
                     cond, tb, fb);
        return 0;
    }
    if (op == 0x2b || op == 0x2c) return emit_switch(x, b, ins);
    if (op == 0x0e) { dcsb_add(&x->body, "    return;\n"); return 0; }
    if (op >= 0x0f && op <= 0x11) {
        uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
        const char *rp = x->sig ? strchr(x->sig, ')') : NULL;
        const char *ret = rp ? rp + 1 : "V";
        char val[1000];
        dc_val(x, a, ret, val, sizeof(val));
        dcsb_add(&x->body, "    return %s;\n", val);
        return 0;
    }
    if (op == 0x27) {
        uint32_t a = cf_reg(ins->vA, x->regs, x->ins_count);
        char v[32];
        dc_vref(x, a, CF_T_OBJ, v, sizeof(v));
        dcsb_add(&x->body, "    __ejThrow((Throwable) %s);\n", v);
        return 0;
    }
    return 0;
}

typedef struct { const char *type; int hb; int catchall; } catchcl;

static int collect_catches(dcm *x, uint32_t b, catchcl *out, int cap)
{
    int n = 0;
    uint32_t bs = x->bstart[b], be = x->bend[b];
    for (uint32_t i = 0; i < x->m->catches_count && n < cap; i++) {
        smali_catch_t *ct = &x->m->catches[i];
        int32_t cs = dc_label_real(x, ct->start_label);
        int32_t ce = dc_label_real(x, ct->end_label);
        int32_t hr = dc_label_real(x, ct->handler_label);
        if (cs < 0 || ce < 0 || hr < 0 || cs >= ce) continue;
        if ((int32_t)bs < cs || (int32_t)be > ce) continue;
        int hb = block_of_real(x, hr);
        if (hb < 0) continue;
        int catchall = ct->type == NULL;
        /* dedupe identical clauses */
        int dup = 0;
        for (int k = 0; k < n; k++) {
            if (out[k].hb == hb && out[k].catchall == catchall &&
                ((!catchall && out[k].type && strcmp(out[k].type, ct->type) == 0) ||
                 catchall))
                dup = 1;
        }
        if (dup) continue;
        out[n].type = ct->type;
        out[n].hb = hb;
        out[n].catchall = catchall;
        n++;
    }
    return n;
}

static void emit_catch_clause(dcm *x, const catchcl *cl, int ncl)
{
    dcsb_add(&x->body, "            } catch (Throwable __e) {\n");
    int first = 1, done = 0;
    for (int i = 0; i < ncl && !done; i++) {
        if (cl[i].catchall) {
            if (first) dcsb_add(&x->body, "                __exc = __e; __state = %d; break;\n", cl[i].hb);
            else dcsb_add(&x->body, "                else { __exc = __e; __state = %d; break; }\n", cl[i].hb);
            done = 1;
            break;
        }
        char jt[512];
        dc_jtype(cl[i].type, jt, sizeof(jt));
        dcsb_add(&x->body, "                %sif (__e instanceof %s) { __exc = __e; __state = %d; break; }\n",
                 first ? "" : "else ", jt, cl[i].hb);
        first = 0;
    }
    if (!done) {
        if (first) dcsb_add(&x->body, "                __ejThrow(__e);\n");
        else dcsb_add(&x->body, "                else { __ejThrow(__e); }\n");
    }
    dcsb_add(&x->body, "            }\n");
}

int dc_emit_blocks(dcm *x)
{
    int need_sm = x->nb > 1;
    for (uint32_t r = 0; r < x->n_real && !need_sm; r++)
        if (dc_is_branch(x->m->insns[x->orig[r]].op)) need_sm = 1;
    if (need_sm && x->ctor_hoist) x->hoist_next = 1;
    for (uint32_t b = 0; b < (uint32_t)x->nb && !x->err; b++) {
        catchcl cls[16];
        int ncl = collect_catches(x, b, cls, 16);
        if (need_sm) dcsb_add(&x->body, "    case %u:\n", b);
        if (ncl) dcsb_add(&x->body, "        try {\n");
        int term_done = 0;
        for (uint32_t ri = x->bstart[b]; ri < x->bend[b] && !x->err; ri++) {
            const smali_insn_t *ins = &x->m->insns[x->orig[ri]];
            uint8_t op = ins->op;
            if (op >= 0x0a && op <= 0x0c) {
                if (dc_emit_move_result(x, ri) != 0) break;
                continue;
            }
            dc_pending_flush(x);
            if (is_term(op)) {
                x->pend_kind = 0;
                if (dc_emit_term(x, b, ri) != 0) break;
                term_done = 1;
                break;
            }
            int rc = dc_emit_insn(x, ri);
            if (rc != 0) {
                if (rc > 0) dc_fail(x, "unsupported opcode 0x%02x at insn %u", op, x->orig[ri]);
                break;
            }
        }
        dc_pending_flush(x);
        if (x->err) break;
        if (!term_done) {
            if (need_sm) {
                if (b + 1 < (uint32_t)x->nb)
                    dcsb_add(&x->body, "    __state = %u; break;\n", b + 1);
                else
                    dcsb_add(&x->body, "    throw new RuntimeException(\"fell off end\");\n");
            } else {
                const char *rp = x->sig ? strchr(x->sig, ')') : NULL;
                if (rp && rp[1] == 'V') dcsb_add(&x->body, "    return;\n");
                else dcsb_add(&x->body, "    throw new RuntimeException(\"fell off end\");\n");
            }
        }
        if (ncl && !x->err) emit_catch_clause(x, cls, ncl);
    }
    return 0;
}

