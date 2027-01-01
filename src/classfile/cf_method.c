#include "cf_internal.h"
#include "cf_jvm.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define METHOD_FLAG_MASK (0x0001u|0x0002u|0x0004u|0x0008u|0x0010u|0x0020u|0x0040u|0x0080u|0x0100u|0x0400u|0x0800u|0x1000u)

static void build_slots(cf_x *x, smali_method_def_t *m)
{
    uint32_t regs = x->regs;
    uint32_t pr = x->param_base;
    uint16_t next = 0;
    if (!x->is_static && pr < regs) {
        x->slot[pr++] = 0;
        next = 1;
        if (pr <= regs) x->types[pr - 1] = CF_T_OBJ;
    }
    const char *sig = m->signature ? m->signature : "()V";
    const char *p = strchr(sig, '(');
    p = p ? p + 1 : sig;
    (void)0;
    while (*p && *p != ')') {
        int wide = 0;
        const char *nx = NULL;
        int k = cf_desc_kind(p, &wide, &nx);
        if (pr < regs) {
            x->slot[pr] = next;
            x->types[pr] = (uint8_t)(k == CF_T_UNK ? CF_T_INT : k);
        }
        if (wide && pr + 1 < regs) x->slot[pr + 1] = next + 1;
        next = (uint16_t)(next + (wide ? 2 : 1));
        pr += wide ? 2 : 1;
        if (!nx || nx == p) break;
        p = nx;
    }
    for (uint32_t r = 0; r < x->param_base; r++) {
        x->slot[r] = next;
        next = (uint16_t)(next + 2);
    }
    x->res_slot = next;
    x->max_locals = (uint16_t)(next + 2);
}

void cf_method_spec_free(cf_method_spec *m)
{
    if (!m) return;
    free(m->code);
    free(m->excs);
    m->code = NULL;
    m->excs = NULL;
}

static int patch_fixups(cf_x *x)
{
    for (int i = 0; i < x->n_fix16; i++) {
        uint32_t t = x->fix16[i].target;
        int32_t target = (int32_t)x->insn_off[t < x->m->insns_count ? t : x->m->insns_count];
        int32_t delta = target - (int32_t)x->fix16[i].base;
        if (delta < -32768 || delta > 32767) return -1;
        if (cf_buf_patch_u2(&x->code, x->fix16[i].pos, (uint16_t)(delta & 0xFFFF)) != 0) return -1;
    }
    for (int i = 0; i < x->n_fix32; i++) {
        uint32_t t = x->fix32[i].target;
        uint32_t target = x->insn_off[t < x->m->insns_count ? t : x->m->insns_count];
        uint32_t delta = target - x->fix32[i].base;
        if (cf_buf_patch_u4(&x->code, x->fix32[i].pos, delta) != 0) return -1;
    }
    return 0;
}

static int build_exceptions(cf_x *x, cf_method_spec *out)
{
    cf_x *c = x;
    if (c->m->catches_count == 0) return 0;
    cf_exc_spec *tab = calloc(c->m->catches_count, sizeof(*tab));
    if (!tab) return -1;
    int n = 0;
    for (uint32_t i = 0; i < c->m->catches_count; i++) {
        smali_catch_t *ct = &c->m->catches[i];
        uint32_t s, e, h;
        if (cf_label_insn(c, ct->start_label, &s) != 0 ||
            cf_label_insn(c, ct->end_label, &e) != 0 ||
            cf_label_insn(c, ct->handler_label, &h) != 0) {
            free(tab);
            return -1;
        }
        cf_exc_spec *row = &tab[n++];
        row->start_pc = (uint16_t)c->insn_off[s < c->m->insns_count ? s : c->m->insns_count];
        row->end_pc = (uint16_t)c->insn_off[e < c->m->insns_count ? e : c->m->insns_count];
        row->handler_pc = (uint16_t)c->insn_off[h < c->m->insns_count ? h : c->m->insns_count];
        row->catch_type = 0;
        if (ct->type) {
            char cls[256];
            if (cf_desc_to_internal(ct->type, cls, sizeof(cls)) == 0)
                row->catch_type = cf_cp_class(c->cp, cls);
        }
    }
    out->excs = tab;
    out->n_exc = n;
    return 0;
}

int cf_translate_method(cf_cp *cp, smali_method_def_t *m, cf_method_spec *out)
{
    memset(out, 0, sizeof(*out));
    out->access = (uint16_t)(m->access_flags & METHOD_FLAG_MASK);
    out->name = m->name;
    out->desc = m->signature ? m->signature : "()V";
    if (m->access_flags & (0x400u | 0x100u)) return 0; /* abstract / native */

    uint32_t regs = m->registers_count;
    if (regs == 0) regs = m->locals_count + m->ins_count;
    uint32_t ins_count = m->ins_count;
    if (regs == 0 && m->insns_count == 0) { out->has_code = 0; return 0; }
    if (regs == 0) regs = ins_count;
    if (regs > 4096 || ins_count > regs) return -1;

    cf_x x;
    memset(&x, 0, sizeof(x));
    x.cp = cp;
    x.m = m;
    x.regs = regs;
    x.ins_count = ins_count;
    x.param_base = regs - ins_count;
    x.is_static = (m->access_flags & 8u) != 0;
    x.types = calloc(regs ? regs : 1, 1);
    x.slot = calloc(regs ? regs : 1, sizeof(int32_t));
    x.arr_elem = calloc(regs ? regs : 1, 1);
    x.insn_off = calloc(m->insns_count + 1, sizeof(uint32_t));
    x.handler_start = calloc(m->insns_count ? m->insns_count : 1, sizeof(int));
    if (!x.types || !x.slot || !x.arr_elem || !x.insn_off || !x.handler_start) goto fail;
    int rw = 0;
    int rk = cf_sig_ret_kind(out->desc, &rw);
    x.ret_kind = rk;
    x.ret_wide = rw;

    build_slots(&x, m);
    for (uint32_t i = 0; i < m->catches_count; i++) {
        uint32_t h;
        if (cf_label_insn(&x, m->catches[i].handler_label, &h) == 0 && h < m->insns_count)
            x.handler_start[h] = 1;
    }

    cf_types_run(&x);

    for (uint32_t i = 0; i < m->insns_count; i++) {
        x.cur = i;
        if (x.state) memcpy(x.types, x.state + (size_t)i * x.regs, x.regs);
        x.insn_off[i] = (uint32_t)x.code.len;
        const smali_insn_t *ins = &m->insns[i];
        if (ins->fmt >= 101) continue; /* payload pseudo instruction */
        if (x.handler_start[i] && ins->op != 0x0d) {
            if (cf_e1(&x, JV_POP) != 0) goto fail;
        }
        if (cf_emit_insn(&x, ins) < 0 || x.error) {
            if (getenv("EJ_CF_DEBUG"))
                fprintf(stderr, "cf: %s failed at insn %u op 0x%02x\n", out->name, i, ins->op);
            goto fail;
        }
    }
    x.insn_off[m->insns_count] = (uint32_t)x.code.len;
    if (patch_fixups(&x) != 0) {
        if (getenv("EJ_CF_DEBUG")) fprintf(stderr, "cf: %s fixup failed\n", out->name);
        goto fail;
    }

    out->has_code = 1;
    out->max_stack = 64;
    out->max_locals = x.max_locals;
    out->code = x.code.data;
    out->code_len = x.code.len;
    x.code.data = NULL;
    if (build_exceptions(&x, out) != 0) {
        if (getenv("EJ_CF_DEBUG")) fprintf(stderr, "cf: %s exceptions failed\n", out->name);
        goto fail;
    }
    free(x.types); free(x.state); free(x.slot); free(x.arr_elem); free(x.insn_off); free(x.handler_start);
    free(x.fix16); free(x.fix32);
    return 0;
fail:
    free(x.types); free(x.state); free(x.slot); free(x.arr_elem); free(x.insn_off); free(x.handler_start);
    free(x.fix16); free(x.fix32);
    cf_buf_free(&x.code);
    cf_method_spec_free(out);
    return -1;
}
