#include "jvm_emit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t fbits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
static uint64_t dbits(double d) { uint64_t b; memcpy(&b, &d, 8); return b; }

static void escape_str(jsb *b, const char *s)
{
    jsb_addf(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') jsb_addf(b, "\\%c", *p);
        else if (*p == '\n') jsb_addf(b, "\\n");
        else if (*p == '\t') jsb_addf(b, "\\t");
        else if (*p == '\r') jsb_addf(b, "\\r");
        else jsb_addf(b, "%c", *p);
    }
    jsb_addf(b, "\"");
}

static int emit_const(jctx *x, jstate *st, uint8_t kind, uint64_t bits)
{
    int pos = st_words(st);
    if (kind == JK_LONG || kind == JK_DOUBLE)
        jsb_addf(&x->out, "    const-wide v%u, 0x%llxL\n", rstack(x, pos), (unsigned long long)bits);
    else
        jsb_addf(&x->out, "    const v%u, 0x%x\n", rstack(x, pos), (uint32_t)bits);
    st_push(st, kind);
    return 0;
}

static int do_load(jctx *x, jstate *st, uint8_t kind, int slot)
{
    int pos = st_words(st);
    emit_move_kind(x, kind, rstack(x, pos), rlocal(x, slot));
    st_push(st, kind);
    return 0;
}

static int do_store(jctx *x, jstate *st, uint8_t kind, int slot)
{
    uint8_t popped = (uint8_t)st_pop(st);
    uint32_t src = rstack(x, st_words(st));
    if (popped == JK_EXC) {
        /* catch handler entry: exception arrives in the DEX move-exception form */
        jsb_addf(&x->out, "    move-exception v%u\n", rlocal(x, slot));
        return 0;
    }
    emit_move_kind(x, kind, rlocal(x, slot), src);
    return 0;
}

static const uint8_t LOAD_KIND[5] = { JK_INT, JK_LONG, JK_FLOAT, JK_DOUBLE, JK_OBJ };

static int emit_simple(jctx *x, const jvm_insn *in, jstate *st)
{
    uint8_t op = in->op;
    if (op == 0x00) return 0;
    if (op == 0x01) return emit_const(x, st, JK_OBJ, 0);
    if (op >= 0x02 && op <= 0x08) return emit_const(x, st, JK_INT, (uint64_t)(int64_t)(op - 0x03));
    if (op == 0x09 || op == 0x0a) return emit_const(x, st, JK_LONG, (uint64_t)(op - 0x09));
    if (op >= 0x0b && op <= 0x0d) return emit_const(x, st, JK_FLOAT, fbits((float)(op - 0x0b)));
    if (op == 0x0e || op == 0x0f) {
        return emit_const(x, st, JK_DOUBLE, dbits(op == 0x0e ? 0.0 : 1.0));
    }
    if (op == 0x10 || op == 0x11) return emit_const(x, st, JK_INT, (uint64_t)(int64_t)in->imm);
    if (op == 0x12 || op == 0x13 || op == 0x14) {
        uint16_t ci = (uint16_t)in->imm;
        int tag = jcf_cp_tag(x->c, ci);
        const jcf_cp *e = &x->c->cp[ci];
        if (op == 0x14) {
            if (tag == 5) return emit_const(x, st, JK_LONG, e->wide);
            if (tag == 6) return emit_const(x, st, JK_DOUBLE, e->wide);
            x->err = 1;
            return -1;
        }
        if (tag == 3) return emit_const(x, st, JK_INT, e->bits);
        if (tag == 4) return emit_const(x, st, JK_FLOAT, e->bits);
        if (tag == 8) {
            int pos = st_words(st);
            const char *s = jcf_cp_utf8(x->c, e->a);
            jsb_addf(&x->out, "    const-string v%u, ", rstack(x, pos));
            escape_str(&x->out, s ? s : "");
            jsb_addf(&x->out, "\n");
            st_push(st, JK_OBJ);
            return 0;
        }
        if (tag == 7) {
            int pos = st_words(st);
            const char *n = jcf_cp_utf8(x->c, e->a);
            char tmp[512];
            if (n) {
                if (n[0] == '[') snprintf(tmp, sizeof(tmp), "%s", n);
                else snprintf(tmp, sizeof(tmp), "L%s;", n);
            } else tmp[0] = '\0';
            jsb_addf(&x->out, "    const-class v%u, %s\n", rstack(x, pos), tmp);
            st_push(st, JK_OBJ);
            return 0;
        }
        x->err = 1;
        return -1;
    }
    if (op >= 0x15 && op <= 0x19) return do_load(x, st, LOAD_KIND[op - 0x15], in->imm);
    if (op >= 0x1a && op <= 0x1d) return do_load(x, st, JK_INT, op - 0x1a);
    if (op >= 0x1e && op <= 0x21) return do_load(x, st, JK_LONG, op - 0x1e);
    if (op >= 0x22 && op <= 0x25) return do_load(x, st, JK_FLOAT, op - 0x22);
    if (op >= 0x26 && op <= 0x29) return do_load(x, st, JK_DOUBLE, op - 0x26);
    if (op >= 0x2a && op <= 0x2d) return do_load(x, st, JK_OBJ, op - 0x2a);
    if (op >= 0x36 && op <= 0x3a) {
        uint8_t k = LOAD_KIND[op - 0x36];
        return do_store(x, st, k, in->imm);
    }
    if (op >= 0x3b && op <= 0x3e) return do_store(x, st, JK_INT, op - 0x3b);
    if (op >= 0x3f && op <= 0x42) return do_store(x, st, JK_LONG, op - 0x3f);
    if (op >= 0x43 && op <= 0x46) return do_store(x, st, JK_FLOAT, op - 0x43);
    if (op >= 0x47 && op <= 0x4a) return do_store(x, st, JK_DOUBLE, op - 0x47);
    if (op >= 0x4b && op <= 0x4e) return do_store(x, st, JK_OBJ, op - 0x4b);
    return 1;
}

int jvm_emit_opcode(jctx *x, int idx, jstate *st)
{
    const jvm_insn *in = &x->il.v[idx];
    int rc = emit_simple(x, in, st);
    if (rc == 1) rc = jvm_emit_flow(x, idx, st);
    if (rc == 1) rc = jvm_emit_math(x, idx, st);
    if (rc == 1) rc = jvm_emit_ref(x, idx, st);
    if (rc == 1) {
        if (getenv("EJ_CF_DEBUG"))
            fprintf(stderr, "unsupported opcode 0x%02x at %u in %s%s\n",
                    in->op, in->off, x->m->name, x->m->desc);
        x->err = 1;
        return -1;
    }
    return rc;
}
