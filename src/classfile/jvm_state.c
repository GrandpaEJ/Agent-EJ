#include "jvm_emit.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int jsb_addf(jsb *b, const char *fmt, ...)
{
    char stack[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(stack, sizeof(stack), fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if (b->len + (size_t)n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 512;
        while (cap < b->len + (size_t)n + 1) cap *= 2;
        char *p = realloc(b->buf, cap);
        if (!p) return -1;
        b->buf = p;
        b->cap = cap;
    }
    if ((size_t)n < sizeof(stack)) {
        memcpy(b->buf + b->len, stack, (size_t)n);
        b->len += (size_t)n;
    } else {
        va_list ap2;
        va_start(ap2, fmt);
        vsnprintf(b->buf + b->len, b->cap - b->len, fmt, ap2);
        va_end(ap2);
        b->len += (size_t)n;
    }
    b->buf[b->len] = '\0';
    return 0;
}

void jsb_free(jsb *b)
{
    free(b->buf);
    b->buf = NULL;
    b->len = b->cap = 0;
}

int jk_width(uint8_t k)
{
    return (k == JK_LONG || k == JK_DOUBLE) ? 2 : 1;
}

int st_words(const jstate *s)
{
    int w = 0;
    for (int i = 0; i < s->n; i++) w += jk_width(s->k[i]);
    return w;
}

int st_pop(jstate *s)
{
    if (s->n <= 0) return 0;
    return s->k[--s->n];
}

void st_push(jstate *s, uint8_t k)
{
    if (s->n >= JST_MAX) return;
    s->k[s->n++] = k;
}

int desc_kind(const char *d)
{
    if (!d || !*d) return JK_OBJ;
    switch (*d) {
    case 'F': return JK_FLOAT;
    case 'J': return JK_LONG;
    case 'D': return JK_DOUBLE;
    case 'L': case '[': return JK_OBJ;
    default: return JK_INT;
    }
}

uint32_t rlocal(jctx *x, int slot)
{
    if (slot < x->ins_slots) return (uint32_t)(x->regs - x->ins_slots + slot);
    return (uint32_t)(x->stk_words + 2 + (slot - x->ins_slots));
}

uint32_t rstack(jctx *x, int word)
{
    (void)x;
    return (uint32_t)word;
}

int label_for(jctx *x, int insn_idx)
{
    if (insn_idx < 0 || (uint32_t)insn_idx >= x->il.count) {
        x->err = 1;
        return 0;
    }
    if (x->lab[insn_idx] < 0) x->lab[insn_idx] = x->nlab++;
    return x->lab[insn_idx];
}

int label_for_offset(jctx *x, int32_t off)
{
    int idx = jvm_find_insn(&x->il, off);
    if (idx >= 0) return label_for(x, idx);
    if (off >= (int32_t)x->m->code_len) {
        if (x->end_lab < 0) x->end_lab = x->nlab++;
        return x->end_lab;
    }
    x->err = 1;
    return 0;
}

void save_state(jctx *x, int insn_idx, const jstate *s)
{
    if (insn_idx < 0 || (uint32_t)insn_idx >= x->il.count) return;
    if (!x->sv_valid[insn_idx]) {
        x->sv[insn_idx] = *s;
        x->sv_valid[insn_idx] = 1;
    }
}

void emit_move_kind(jctx *x, uint8_t kind, uint32_t dst, uint32_t src)
{
    const char *op = (kind == JK_OBJ) ? "move-object"
                   : (kind == JK_LONG || kind == JK_DOUBLE) ? "move-wide" : "move";
    if (dst <= 15 && src <= 15) {
        jsb_addf(&x->out, "    %s v%u, v%u\n", op, dst, src);
    } else if (dst <= 255 && src <= 65535) {
        jsb_addf(&x->out, "    %s/from16 v%u, v%u\n", op, dst, src);
    } else {
        jsb_addf(&x->out, "    %s/16 v%u, v%u\n", op, dst, src);
    }
}

void emit_move(jctx *x, uint8_t kind, uint32_t dst, uint32_t src)
{
    if (dst == src && kind != JK_LONG && kind != JK_DOUBLE && kind != JK_OBJ)
        return; /* no-op self move still needed for object/wide; keep simple */
    if (dst == src) return;
    emit_move_kind(x, kind, dst, src);
}
