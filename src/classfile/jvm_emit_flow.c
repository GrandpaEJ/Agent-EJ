#include "jvm_emit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int target_idx(jctx *x, int32_t off)
{
    int idx = jvm_find_insn(&x->il, off);
    if (idx < 0) { x->err = 1; return 0; }
    return idx;
}

static int emit_ifz(jctx *x, const jvm_insn *in, jstate *st)
{
    static const char *mn[6] = { "if-eqz", "if-nez", "if-ltz", "if-gez", "if-gtz", "if-lez" };
    int which;
    if (in->op >= 0x99 && in->op <= 0x9e) which = in->op - 0x99;
    else if (in->op == 0xc6) which = 0;
    else if (in->op == 0xc7) which = 1;
    else return 1;
    st_pop(st);
    uint32_t r = rstack(x, st_words(st));
    int lbl = label_for(x, target_idx(x, in->imm));
    jsb_addf(&x->out, "    %s v%u, :L%d\n", mn[which], r, lbl);
    return 0;
}

static int emit_if2(jctx *x, const jvm_insn *in, jstate *st)
{
    static const char *mn[8] = {
        "if-eq", "if-ne", "if-lt", "if-ge", "if-gt", "if-le", "if-eq", "if-ne"
    };
    if (in->op < 0x9f || in->op > 0xa6) return 1;
    st_pop(st); /* b */
    uint32_t rb = rstack(x, st_words(st));
    uint32_t wb = rstack(x, 0); (void)wb;
    st_pop(st); /* a */
    uint32_t ra = rstack(x, st_words(st));
    /* rb was recorded before a was popped: it is one entry above a's words */
    int lbl = label_for(x, target_idx(x, in->imm));
    jsb_addf(&x->out, "    %s v%u, v%u, :L%d\n", mn[in->op - 0x9f], ra, rb, lbl);
    return 0;
}

static int emit_switch(jctx *x, const jvm_insn *in, jstate *st)
{
    st_pop(st);
    uint32_t key = rstack(x, st_words(st));
    int pid = x->nlab++;
    if (in->op == 0xaa) { /* tableswitch -> packed-switch */
        jsb_addf(&x->out, "    packed-switch v%u, :L%d\n", key, pid);
        jsb_addf(&x->pay, "    :L%d\n    .packed-switch 0x%x\n", pid, (int32_t)in->imm);
        for (uint32_t i = 0; i < in->npairs; i++)
            jsb_addf(&x->pay, "        :L%d\n",
                     label_for(x, target_idx(x, in->targets[i])));
        jsb_addf(&x->pay, "    .end packed-switch\n");
        int dflt = label_for(x, target_idx(x, in->def));
        /* fallthrough target is the default: emit a goto-free label via payload?
         * smali has no default entry in .packed-switch; the default is the
         * instruction following the switch, so jump to the default explicitly. */
        jsb_addf(&x->out, "    goto :L%d\n", dflt);
        return 0;
    }
    jsb_addf(&x->out, "    sparse-switch v%u, :L%d\n", key, pid);
    jsb_addf(&x->pay, "    :L%d\n    .sparse-switch\n", pid);
    for (uint32_t i = 0; i < in->npairs; i++)
        jsb_addf(&x->pay, "        0x%x -> :L%d\n", (uint32_t)in->keys[i],
                 label_for(x, target_idx(x, in->targets[i])));
    jsb_addf(&x->pay, "    .end sparse-switch\n");
    jsb_addf(&x->out, "    goto :L%d\n", label_for(x, target_idx(x, in->def)));
    return 0;
}

static int emit_stackop(jctx *x, const jvm_insn *in, jstate *st)
{
    uint8_t op = in->op;
    if (op == 0x57) { st_pop(st); return 0; } /* pop */
    if (op == 0x58) { /* pop2 */
        int n = st->n;
        if (n > 0 && jk_width(st->k[n - 1]) == 2) st_pop(st);
        else { st_pop(st); st_pop(st); }
        return 0;
    }
    if (st->n == 0) { x->err = 1; return -1; }
    if (op == 0x59) { /* dup */
        uint8_t k = st->k[st->n - 1];
        int w = jk_width(k);
        int src = st_words(st) - w;
        int dst = st_words(st);
        emit_move_kind(x, k, rstack(x, dst), rstack(x, src));
        st_push(st, k);
        return 0;
    }
    if (op == 0x5b) { /* dup_x1: [b][a] -> [a][b][a] */
        if (st->n < 2) { x->err = 1; return -1; }
        int sp = st_words(st);
        uint8_t a = st->k[st->n - 1], b = st->k[st->n - 2];
        uint32_t tmp = (uint32_t)x->scratch;
        emit_move_kind(x, b, tmp, rstack(x, sp - 2));
        emit_move_kind(x, a, rstack(x, sp - 2), rstack(x, sp - 1));
        emit_move_kind(x, b, rstack(x, sp - 1), tmp);
        emit_move_kind(x, a, rstack(x, sp), rstack(x, sp - 2));
        st->k[st->n - 2] = a;
        st->k[st->n - 1] = b;
        st_push(st, a);
        return 0;
    }
    if (op == 0x5c) { /* dup2 */
        int n = st->n;
        uint8_t top = st->k[n - 1];
        if (jk_width(top) == 2) {
            int src = st_words(st) - 2, dst = st_words(st);
            emit_move_kind(x, top, rstack(x, dst), rstack(x, src));
            st_push(st, top);
            return 0;
        }
        if (n < 2) { x->err = 1; return -1; }
        int sp = st_words(st);
        uint8_t a = st->k[n - 1], b = st->k[n - 2];
        emit_move_kind(x, b, rstack(x, sp), rstack(x, sp - 2));
        emit_move_kind(x, a, rstack(x, sp + 1), rstack(x, sp - 1));
        st_push(st, b);
        st_push(st, a);
        return 0;
    }
    if (op == 0x5f) { /* swap */
        if (st->n < 2) { x->err = 1; return -1; }
        int sp = st_words(st);
        uint32_t tmp = (uint32_t)x->scratch;
        emit_move_kind(x, st->k[st->n - 1], tmp, rstack(x, sp - 2));
        emit_move_kind(x, st->k[st->n - 1], rstack(x, sp - 2), rstack(x, sp - 1));
        emit_move_kind(x, st->k[st->n - 1], rstack(x, sp - 1), tmp);
        uint8_t a = st->k[st->n - 1], b = st->k[st->n - 2];
        st->k[st->n - 1] = b;
        st->k[st->n - 2] = a;
        return 0;
    }
    return 1;
}

int jvm_emit_flow(jctx *x, int idx, jstate *st)
{
    const jvm_insn *in = &x->il.v[idx];
    uint8_t op = in->op;
    if (op >= 0x99 && op <= 0x9e) return emit_ifz(x, in, st);
    if (op >= 0x9f && op <= 0xa6) return emit_if2(x, in, st);
    if (op == 0xc6 || op == 0xc7) return emit_ifz(x, in, st);
    if (op == 0xa7 || op == 0xc8) {
        int lbl = label_for(x, target_idx(x, in->imm));
        jsb_addf(&x->out, "    goto :L%d\n", lbl);
        return 0;
    }
    if (op == 0xa8 || op == 0xa9 || op == 0xc9) { x->err = 1; return -1; }
    if (op == 0xaa || op == 0xab) return emit_switch(x, in, st);
    if (op >= 0xac && op <= 0xb1) {
        if (op == 0xb1) {
            jsb_addf(&x->out, "    return-void\n");
            return 0;
        }
        uint8_t k = st_pop(st);
        uint32_t r = rstack(x, st_words(st));
        int wide = (op == 0xad || op == 0xaf);
        jsb_addf(&x->out, "    %s v%u\n", wide ? "return-wide" : "return", r);
        (void)k;
        return 0;
    }
    if (op >= 0x57 && op <= 0x5f) return emit_stackop(x, in, st);
    return 1;
}
