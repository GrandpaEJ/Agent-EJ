#include "jvm_emit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t reg; uint8_t kind; const char *ad; } parg;

/* String constant payload for cp entries of tag 8. */
static const char *cp_str(const jcf_class *c, uint16_t idx)
{
    if (jcf_cp_tag(c, idx) != 8) return NULL;
    return jcf_cp_utf8(c, c->cp[idx].a);
}

/* Text of a bootstrap argument constant (String/Integer/Long/Float/Double). */
static int const_text(const jcf_class *c, uint16_t idx, char *buf, size_t cap)
{
    const jcf_cp *e = idx && idx < c->cp_count ? &c->cp[idx] : NULL;
    if (!e) return -1;
    switch (e->tag) {
    case 8: {
        const char *s = jcf_cp_utf8(c, e->a);
        snprintf(buf, cap, "%s", s ? s : "");
        return 0;
    }
    case 3: snprintf(buf, cap, "%d", (int32_t)e->bits); return 0;
    case 5: snprintf(buf, cap, "%lld", (long long)e->wide); return 0;
    case 4: {
        float f;
        memcpy(&f, &e->bits, 4);
        snprintf(buf, cap, "%.9g", (double)f);
        return 0;
    }
    case 6: {
        double d;
        memcpy(&d, &e->wide, 8);
        snprintf(buf, cap, "%.17g", d);
        return 0;
    }
    default: return -1;
    }
}

static int boot_concat(const jcf_class *c, const jcf_boot *b, const char *nm)
{
    if (strcmp(nm, "makeConcatWithConstants") != 0 && strcmp(nm, "makeConcat") != 0)
        return 0;
    if (jcf_cp_tag(c, b->method_ref) != 15) return 0;
    uint16_t ref = c->cp[b->method_ref].b;
    const char *cls = jcf_cp_class_name(c, jcf_cp_member_class(c, ref));
    return cls && strcmp(cls, "java/lang/invoke/StringConcatFactory") == 0;
}

static void quote_str(jctx *x, uint32_t t, const char *s, size_t len)
{
    jsb_addf(&x->out, "    const-string v%u, \"", t);
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '"' || ch == '\\') jsb_addf(&x->out, "\\%c", ch);
        else if (ch == '\n') jsb_addf(&x->out, "\\n");
        else if (ch == '\t') jsb_addf(&x->out, "\\t");
        else if (ch == '\r') jsb_addf(&x->out, "\\r");
        else jsb_addf(&x->out, "%c", ch);
    }
    jsb_addf(&x->out, "\"\n");
}

static void flush_text(jctx *x, char *txt, size_t *tl)
{
    uint32_t sb = (uint32_t)x->scratch, t = sb + 1;
    if (*tl == 0) return;
    quote_str(x, t, txt, *tl);
    jsb_addf(&x->out, "    invoke-virtual {v%u, v%u}, "
                      "Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;\n",
             sb, t);
    *tl = 0;
}

static void append_arg(jctx *x, const parg *a)
{
    uint32_t sb = (uint32_t)x->scratch;
    if (jk_width(a->kind) == 2)
        jsb_addf(&x->out, "    invoke-virtual {v%u, v%u, v%u}, "
                          "Ljava/lang/StringBuilder;->append(%s)Ljava/lang/StringBuilder;\n",
                 sb, a->reg, a->reg + 1, a->ad);
    else
        jsb_addf(&x->out, "    invoke-virtual {v%u, v%u}, "
                          "Ljava/lang/StringBuilder;->append(%s)Ljava/lang/StringBuilder;\n",
                 sb, a->reg, a->ad);
}

static void parse_params(const char *ds, uint8_t *pk, const char **ad, int *np_out)
{
    int np = 0;
    const char *p = strchr(ds, '(');
    if (!p) { *np_out = 0; return; }
    p++;
    while (*p && *p != ')' && np < 32) {
        const char *s = p;
        if (*p == 'J') { pk[np] = JK_LONG; ad[np] = "J"; p++; }
        else if (*p == 'D') { pk[np] = JK_DOUBLE; ad[np] = "D"; p++; }
        else if (*p == 'F') { pk[np] = JK_FLOAT; ad[np] = "F"; p++; }
        else if (*p == 'Z') { pk[np] = JK_INT; ad[np] = "Z"; p++; }
        else if (*p == 'C') { pk[np] = JK_INT; ad[np] = "C"; p++; }
        else if (*p == 'B' || *p == 'S' || *p == 'I') { pk[np] = JK_INT; ad[np] = "I"; p++; }
        else if (*p == '[') {
            while (*p == '[') p++;
            if (*p == 'L') { while (*p && *p != ';') p++; if (*p) p++; }
            else if (*p) p++;
            ad[np] = (p - s == 2 && s[1] == 'C') ? "[C" : "Ljava/lang/Object;";
            pk[np] = JK_OBJ;
        } else {
            while (*p && *p != ';') p++;
            if (*p) p++;
            pk[np] = JK_OBJ;
            ad[np] = "Ljava/lang/Object;";
        }
        np++;
    }
    *np_out = np;
}

int jvm_emit_indy_op(jctx *x, const jvm_insn *in, jstate *st)
{
    uint16_t cp = (uint16_t)in->imm;
    if (jcf_cp_tag(x->c, cp) != 18) { x->err = 1; return -1; }
    const char *nm = jcf_cp_member_name(x->c, cp);
    const char *ds = jcf_cp_member_desc(x->c, cp);
    uint16_t bi = x->c->cp[cp].a;
    if (!nm || !ds || bi >= (uint16_t)x->c->n_boots) { x->err = 1; return -1; }
    const jcf_boot *b = &x->c->boots[bi];
    if (!boot_concat(x->c, b, nm)) { x->err = 1; return -1; }

    uint8_t pk[32];
    const char *ad[32];
    int np = 0;
    parse_params(ds, pk, ad, &np);
    parg args[32];
    for (int i = np - 1; i >= 0; i--) {
        st_pop(st);
        args[i].reg = rstack(x, st_words(st));
        args[i].kind = pk[i];
        args[i].ad = ad[i];
    }
    uint32_t rres = rstack(x, st_words(st));
    uint32_t sb = (uint32_t)x->scratch;
    if (sb + 1 > 15) { x->err = 1; return -1; }
    for (int i = 0; i < np; i++) {
        uint32_t w = (uint32_t)jk_width(args[i].kind);
        if (args[i].reg + w - 1 > 15) { x->err = 1; return -1; }
    }

    const char *recipe = NULL;
    if (strcmp(nm, "makeConcatWithConstants") == 0) {
        if (b->n_args < 1) { x->err = 1; return -1; }
        recipe = cp_str(x->c, b->args[0]);
        if (!recipe) { x->err = 1; return -1; }
    }
    jsb_addf(&x->out, "    new-instance v%u, Ljava/lang/StringBuilder;\n", sb);
    jsb_addf(&x->out, "    invoke-direct {v%u}, Ljava/lang/StringBuilder;-><init>()V\n", sb);

    if (!recipe) {
        for (int i = 0; i < np; i++) append_arg(x, &args[i]);
    } else {
        char txt[900];
        size_t tl = 0;
        int argi = 0, csti = 1;
        for (const char *rp = recipe; *rp; rp++) {
            unsigned char ch = (unsigned char)*rp;
            if (ch == 1) {
                flush_text(x, txt, &tl);
                if (argi >= np) { x->err = 1; return -1; }
                append_arg(x, &args[argi++]);
            } else if (ch == 2) {
                char cb[64];
                if (csti >= b->n_args ||
                    const_text(x->c, b->args[csti++], cb, sizeof(cb)) != 0) {
                    x->err = 1;
                    return -1;
                }
                size_t cl = strlen(cb);
                if (tl + cl >= sizeof(txt)) flush_text(x, txt, &tl);
                if (cl >= sizeof(txt)) { x->err = 1; return -1; }
                memcpy(txt + tl, cb, cl);
                tl += cl;
            } else {
                if (tl + 1 >= sizeof(txt)) flush_text(x, txt, &tl);
                txt[tl++] = (char)ch;
            }
        }
        flush_text(x, txt, &tl);
        if (argi != np) { x->err = 1; return -1; }
    }
    jsb_addf(&x->out, "    invoke-virtual {v%u}, "
                      "Ljava/lang/StringBuilder;->toString()Ljava/lang/String;\n", sb);
    jsb_addf(&x->out, "    move-result-object v%u\n", rres);
    st_push(st, JK_OBJ);
    return 0;
}
