#include "jvm_emit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int ins_slots_for(const jcf_method *m)
{
    int slots = 0;
    if (!(m->access & 0x0008)) slots++; /* this */
    const char *p = strchr(m->desc, '(');
    if (!p) return slots;
    p++;
    while (*p && *p != ')') {
        if (*p == 'J' || *p == 'D') { slots += 2; p++; }
        else if (*p == 'L') { slots++; while (*p && *p != ';') p++; if (*p) p++; }
        else if (*p == '[') {
            slots++;
            while (*p == '[') p++;
            if (*p == 'L') { while (*p && *p != ';') p++; if (*p) p++; }
            else if (*p) p++;
        } else { slots++; p++; }
    }
    return slots;
}

static int is_cond_branch(uint8_t op)
{
    return (op >= 0x99 && op <= 0xa6) || op == 0xc6 || op == 0xc7;
}

static void propagate(jctx *x, int idx, uint8_t op, const jvm_insn *in, const jstate *st)
{
    if (op == 0xa7 || op == 0xc8) {
        save_state(x, jvm_find_insn(&x->il, in->imm), st);
        return;
    }
    if (is_cond_branch(op)) {
        save_state(x, jvm_find_insn(&x->il, in->imm), st);
        save_state(x, idx + 1, st);
        return;
    }
    if (op == 0xaa || op == 0xab) {
        save_state(x, jvm_find_insn(&x->il, in->def), st);
        for (uint32_t i = 0; i < in->npairs; i++)
            save_state(x, jvm_find_insn(&x->il, in->targets[i]), st);
        return;
    }
    if ((op >= 0xac && op <= 0xb1) || op == 0xbf || op == 0xa9) return;
    save_state(x, idx + 1, st);
}

/* Runs the translator over one method. stk_words = operand stack registers;
 * *max_words receives the deepest stack word count seen. */
static int run_pass(const jcf_class *c, const jcf_method *m, const jvm_insn_list *ilp,
                    int max_locals, int ins_slots, int stk_words, int keep_text,
                    jsb *out, int *max_words)
{
    jctx x;
    memset(&x, 0, sizeof(x));
    x.c = c;
    x.m = m;
    x.il = *ilp;
    x.max_locals = max_locals;
    x.ins_slots = ins_slots;
    x.stk_words = stk_words;
    x.regs = stk_words + 2 + max_locals;
    x.scratch = stk_words;
    uint32_t n = ilp->count;
    x.lab = malloc((n ? n : 1) * sizeof(int32_t));
    x.sv = calloc(n ? n : 1, sizeof(jstate));
    x.sv_valid = calloc(n ? n : 1, sizeof(int));
    if (!x.lab || !x.sv || !x.sv_valid) { x.err = 1; goto done; }
    for (uint32_t i = 0; i < n; i++) x.lab[i] = -1;
    x.end_lab = -1;
    for (uint32_t i = 0; i < n; i++) {
        const jvm_insn *in = &ilp->v[i];
        if (is_cond_branch(in->op) || in->op == 0xa7 || in->op == 0xc8) {
            int ti = jvm_find_insn(ilp, in->imm);
            if (ti >= 0) label_for(&x, ti);
        } else if (in->op == 0xaa || in->op == 0xab) {
            int di = jvm_find_insn(ilp, in->def);
            if (di >= 0) label_for(&x, di);
            for (uint32_t k = 0; k < in->npairs; k++) {
                int ti = jvm_find_insn(ilp, in->targets[k]);
                if (ti >= 0) label_for(&x, ti);
            }
        }
    }
    for (int e = 0; e < m->n_exc; e++) {
        label_for_offset(&x, (int32_t)m->excs[e].start);
        label_for_offset(&x, (int32_t)m->excs[e].end);
        label_for_offset(&x, (int32_t)m->excs[e].handler);
    }
    if (n > 0) { x.sv_valid[0] = 1; x.sv[0].n = 0; }
    for (int e = 0; e < m->n_exc; e++) {
        int hi = jvm_find_insn(ilp, (int32_t)m->excs[e].handler);
        if (hi < 0 || x.sv_valid[hi]) continue;
        jstate hs;
        hs.n = 1;
        hs.k[0] = JK_EXC;
        x.sv[hi] = hs;
        x.sv_valid[hi] = 1;
    }
    int deepest = 0;
    for (uint32_t i = 0; i < n && !x.err; i++) {
        if (!x.sv_valid[i]) continue;
        jstate st = x.sv[i];
        int w = st_words(&st);
        if (w > deepest) deepest = w;
        if (x.lab[i] >= 0) jsb_addf(&x.out, "    :L%d\n", x.lab[i]);
        const jvm_insn *in = &ilp->v[i];
        if (jvm_emit_opcode(&x, (int)i, &st) < 0 || x.err) { x.err = 1; break; }
        w = st_words(&st);
        if (w > deepest) deepest = w;
        propagate(&x, (int)i, in->op, in, &st);
    }
    if (!x.err) {
        if (x.end_lab >= 0) jsb_addf(&x.out, "    :L%d\n", x.end_lab);
        for (int e = 0; e < m->n_exc; e++) {
            int sl = label_for_offset(&x, (int32_t)m->excs[e].start);
            int el = label_for_offset(&x, (int32_t)m->excs[e].end);
            int hl = label_for_offset(&x, (int32_t)m->excs[e].handler);
            if (m->excs[e].catch_type) {
                const char *cn = jcf_cp_class_name(c, (uint16_t)m->excs[e].catch_type);
                jsb_addf(&x.pay, "    .catch L%s; {:L%d .. :L%d} :L%d\n",
                         cn ? cn : "java/lang/Throwable", sl, el, hl);
            } else {
                jsb_addf(&x.pay, "    .catchall {:L%d .. :L%d} :L%d\n", sl, el, hl);
            }
        }
    }
    if (max_words) *max_words = deepest;
    if (!x.err && keep_text) {
        if (x.out.len) jsb_addf(out, "%s", x.out.buf);
        if (x.pay.len) jsb_addf(out, "%s", x.pay.buf);
    }
done:
    free(x.lab);
    free(x.sv);
    free(x.sv_valid);
    jsb_free(&x.out);
    jsb_free(&x.pay);
    return x.err ? -1 : 0;
}

int jvm_method_to_smali(const jcf_class *c, const jcf_method *m, jsb *out)
{
    jsb_addf(out, ".method ");
    jcf_access_tokens(m->access, m->name, 1, out);
    jsb_addf(out, "%s%s\n", m->name, m->desc);
    int no_body = (m->access & 0x0400) || (m->access & 0x0100);
    if (no_body) {
        jsb_addf(out, ".end method\n");
        return 0;
    }
    if (!m->has_code || m->code_len == 0) {
        /* non-abstract, non-native method without bytecode: corrupt input */
        extern char cf_err_buf[256];
        snprintf(cf_err_buf, 256, "method without code: %s%s", m->name, m->desc);
        return -1;
    }
    jvm_insn_list il;
    if (jvm_decode_all(m->code, m->code_len, &il) != 0) {
        extern char cf_err_buf[256];
        snprintf(cf_err_buf, 256, "decode failed: %s%s", m->name, m->desc);
        return -1;
    }
    int ins_slots = ins_slots_for(m);
    int max_locals = m->max_locals < ins_slots ? ins_slots : m->max_locals;
    int max_words = 0;
    /* Pass 1 measures the operand stack depth; pass 2 emits with the real
     * register layout (stack at v0.., scratch, locals, params at the top). */
    int rc = run_pass(c, m, &il, max_locals, ins_slots, 0, 0, NULL, &max_words);
    if (rc != 0) {
        extern char cf_err_buf[256];
        if (!cf_err_buf[0]) snprintf(cf_err_buf, 256, "emit failed: %s%s", m->name, m->desc);
        jvm_insn_list_free(&il);
        return -1;
    }
    int S = max_words < 2 ? 2 : max_words;
    int regs = S + 2 + max_locals;
    jsb_addf(out, "    .registers %d\n", regs);
    rc = run_pass(c, m, &il, max_locals, ins_slots, S, 1, out, NULL);
    jvm_insn_list_free(&il);
    if (rc != 0) return -1;
    jsb_addf(out, ".end method\n");
    return 0;
}
