#include "jvm_emit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *suffix_for_desc(const char *desc)
{
    switch (desc && desc[0] ? desc[0] : 'I') {
    case 'L': case '[': return "-object";
    case 'J': case 'D': return "-wide";
    case 'Z': return "-boolean";
    case 'B': return "-byte";
    case 'C': return "-char";
    case 'S': return "-short";
    default: return "";
    }
}

static void class_desc(const char *name, char *out, size_t cap)
{
    if (!name) { out[0] = '\0'; return; }
    if (name[0] == '[') snprintf(out, cap, "%s", name);
    else snprintf(out, cap, "L%s;", name);
}

static int emit_field_op(jctx *x, const jvm_insn *in, jstate *st)
{
    uint8_t op = in->op;
    uint16_t cp = (uint16_t)in->imm;
    const char *cls = jcf_cp_class_name(x->c, jcf_cp_member_class(x->c, cp));
    const char *nm = jcf_cp_member_name(x->c, cp);
    const char *ds = jcf_cp_member_desc(x->c, cp);
    if (!cls || !nm || !ds) { x->err = 1; return -1; }
    char cdesc[512];
    class_desc(cls, cdesc, sizeof(cdesc));
    uint8_t k = (uint8_t)desc_kind(ds);
    const char *sfx = suffix_for_desc(ds);
    if (op == 0xb2) { /* getstatic */
        int pos = st_words(st);
        jsb_addf(&x->out, "    sget%s v%u, %s->%s:%s\n", sfx, rstack(x, pos), cdesc, nm, ds);
        st_push(st, k);
        return 0;
    }
    if (op == 0xb3) { /* putstatic */
        st_pop(st);
        uint32_t v = rstack(x, st_words(st));
        jsb_addf(&x->out, "    sput%s v%u, %s->%s:%s\n", sfx, v, cdesc, nm, ds);
        return 0;
    }
    if (op == 0xb4) { /* getfield */
        st_pop(st);
        uint32_t obj = rstack(x, st_words(st));
        jsb_addf(&x->out, "    iget%s v%u, v%u, %s->%s:%s\n", sfx, obj, obj, cdesc, nm, ds);
        st_push(st, k);
        return 0;
    }
    if (op == 0xb5) { /* putfield */
        st_pop(st);
        uint32_t val = rstack(x, st_words(st));
        st_pop(st);
        uint32_t obj = rstack(x, st_words(st));
        jsb_addf(&x->out, "    iput%s v%u, v%u, %s->%s:%s\n", sfx, val, obj, cdesc, nm, ds);
        return 0;
    }
    return 1;
}

static int emit_array_op(jctx *x, const jvm_insn *in, jstate *st)
{
    uint8_t op = in->op;
    static const char *LD[8] = {
        "aget", "aget-wide", "aget", "aget-wide", "aget-object", "aget-byte", "aget-char", "aget-short"
    };
    static const uint8_t LK[8] = {
        JK_INT, JK_LONG, JK_FLOAT, JK_DOUBLE, JK_OBJ, JK_INT, JK_INT, JK_INT
    };
    static const char *ST[8] = {
        "aput", "aput-wide", "aput", "aput-wide", "aput-object", "aput-byte", "aput-char", "aput-short"
    };
    if (op >= 0x2e && op <= 0x35) {
        int n = op - 0x2e;
        st_pop(st); /* index */
        uint32_t idx = rstack(x, st_words(st));
        st_pop(st); /* array */
        uint32_t arr = rstack(x, st_words(st));
        jsb_addf(&x->out, "    %s v%u, v%u, v%u\n", LD[n], arr, arr, idx);
        st_push(st, LK[n]);
        return 0;
    }
    if (op >= 0x4f && op <= 0x56) {
        int n = op - 0x4f;
        st_pop(st); /* value */
        uint32_t val = rstack(x, st_words(st));
        st_pop(st); /* index */
        uint32_t idx = rstack(x, st_words(st));
        st_pop(st); /* array */
        uint32_t arr = rstack(x, st_words(st));
        jsb_addf(&x->out, "    %s v%u, v%u, v%u\n", ST[n], val, arr, idx);
        return 0;
    }
    return 1;
}

/* multianewarray is not a DEX instruction: desugar the way d8 does, through
 * java.lang.reflect.Array.newInstance(primitive/class, int[] dims). */
static int emit_multiarray(jctx *x, const jvm_insn *in, jstate *st)
{
    int dims = in->imm2;
    if (dims < 1 || dims > 255) { x->err = 1; return -1; }
    uint32_t s = (uint32_t)x->scratch, s1 = s + 1;
    if (s1 > 15) { x->err = 1; return -1; }
    const char *cn = jcf_cp_class_name(x->c, (uint16_t)in->imm);
    char desc[512];
    class_desc(cn, desc, sizeof(desc));
    uint32_t dimreg[16];
    if (dims > 16) { x->err = 1; return -1; }
    for (int i = 0; i < dims; i++) {
        st_pop(st);
        dimreg[i] = rstack(x, st_words(st));
        if (dimreg[i] > 255) { x->err = 1; return -1; }
    }
    uint32_t res = rstack(x, st_words(st));
    jsb_addf(&x->out, "    const v%u, %d\n", s, dims);
    jsb_addf(&x->out, "    new-array v%u, v%u, [I\n", s1, s);
    for (int i = 0; i < dims; i++) {
        jsb_addf(&x->out, "    const v%u, %d\n", s, i);
        jsb_addf(&x->out, "    aput v%u, v%u, v%u\n", dimreg[i], s1, s);
    }
    if (desc[0] == '[' && desc[1] != '[' && desc[1] != 'L' &&
        desc[2] == '\0' && desc[1] >= 'B' && desc[1] <= 'Z') {
        static const char *BOX[128] = {
            ['B'] = "Ljava/lang/Byte;", ['C'] = "Ljava/lang/Character;",
            ['D'] = "Ljava/lang/Double;", ['F'] = "Ljava/lang/Float;",
            ['I'] = "Ljava/lang/Integer;", ['J'] = "Ljava/lang/Long;",
            ['S'] = "Ljava/lang/Short;", ['Z'] = "Ljava/lang/Boolean;"
        };
        const char *bn = BOX[(int)desc[1]];
        if (bn) jsb_addf(&x->out, "    sget-object v%u, %s->TYPE:Ljava/lang/Class;\n", s, bn);
        else { x->err = 1; return -1; }
    } else {
        char comp[512];
        snprintf(comp, sizeof(comp), "%s", desc);
        if (comp[0] == '[') {
            size_t cl = strlen(comp);
            if (cl < 1) { x->err = 1; return -1; }
            const char *inner = comp + 1;
            char cname[512];
            if (inner[0] == 'L') snprintf(cname, sizeof(cname), "%.*s", (int)(strlen(inner) - 2), inner + 1);
            else snprintf(cname, sizeof(cname), "%s", inner);
            jsb_addf(&x->out, "    const-class v%u, %s\n", s, inner);
            (void)cname;
        } else if (comp[0] == 'L') {
            jsb_addf(&x->out, "    const-class v%u, %s\n", s, comp);
        } else {
            x->err = 1;
            return -1;
        }
    }
    jsb_addf(&x->out, "    invoke-static {v%u, v%u}, java/lang/reflect/Array->newInstance("
                      "Ljava/lang/Class;[I)Ljava/lang/Object;\n", s, s1);
    jsb_addf(&x->out, "    move-result-object v%u\n", res);
    jsb_addf(&x->out, "    check-cast v%u, %s\n", res, desc);
    st_push(st, JK_OBJ);
    return 0;
}

int jvm_emit_ref(jctx *x, int idx, jstate *st)
{
    const jvm_insn *in = &x->il.v[idx];
    uint8_t op = in->op;
    if (op >= 0xb2 && op <= 0xb5) return emit_field_op(x, in, st);
    if (op >= 0xb6 && op <= 0xba) return jvm_emit_invoke_op(x, in, st);
    if (op == 0x2e || op == 0x2f || op == 0x30 || op == 0x31 || op == 0x32 ||
        op == 0x33 || op == 0x34 || op == 0x35 ||
        (op >= 0x4f && op <= 0x56)) return emit_array_op(x, in, st);
    char cdesc[512];
    if (op == 0xbb) { /* new */
        const char *n = jcf_cp_class_name(x->c, (uint16_t)in->imm);
        class_desc(n, cdesc, sizeof(cdesc));
        int pos = st_words(st);
        jsb_addf(&x->out, "    new-instance v%u, %s\n", rstack(x, pos), cdesc);
        st_push(st, JK_OBJ);
        return 0;
    }
    if (op == 0xbc) { /* newarray */
        static const char *AT[12] = { "?", "?", "?", "?", "[Z", "[C", "[F", "[D", "[B", "[S", "[I", "[J" };
        if (in->imm < 4 || in->imm > 11) { x->err = 1; return -1; }
        st_pop(st);
        uint32_t cnt = rstack(x, st_words(st));
        uint32_t tmp = (uint32_t)x->scratch;
        jsb_addf(&x->out, "    move v%u, v%u\n", tmp, cnt);
        jsb_addf(&x->out, "    new-array v%u, v%u, %s\n", rstack(x, st_words(st)), tmp, AT[in->imm]);
        st_push(st, JK_OBJ);
        return 0;
    }
    if (op == 0xbd) { /* anewarray */
        const char *n = jcf_cp_class_name(x->c, (uint16_t)in->imm);
        char ed[512], ad[530];
        class_desc(n, ed, sizeof(ed));
        snprintf(ad, sizeof(ad), "[%s", ed);
        st_pop(st);
        uint32_t cnt = rstack(x, st_words(st));
        uint32_t tmp = (uint32_t)x->scratch;
        jsb_addf(&x->out, "    move v%u, v%u\n", tmp, cnt);
        jsb_addf(&x->out, "    new-array v%u, v%u, %s\n", rstack(x, st_words(st)), tmp, ad);
        st_push(st, JK_OBJ);
        return 0;
    }
    if (op == 0xbe) { /* arraylength */
        st_pop(st);
        uint32_t a = rstack(x, st_words(st));
        jsb_addf(&x->out, "    array-length v%u, v%u\n", a, a);
        st_push(st, JK_INT);
        return 0;
    }
    if (op == 0xc0) { /* checkcast */
        const char *n = jcf_cp_class_name(x->c, (uint16_t)in->imm);
        class_desc(n, cdesc, sizeof(cdesc));
        st_pop(st);
        uint32_t a = rstack(x, st_words(st));
        jsb_addf(&x->out, "    check-cast v%u, %s\n", a, cdesc);
        st_push(st, JK_OBJ);
        return 0;
    }
    if (op == 0xc1) { /* instanceof */
        const char *n = jcf_cp_class_name(x->c, (uint16_t)in->imm);
        class_desc(n, cdesc, sizeof(cdesc));
        st_pop(st);
        uint32_t a = rstack(x, st_words(st));
        jsb_addf(&x->out, "    instance-of v%u, v%u, %s\n", a, a, cdesc);
        st_push(st, JK_INT);
        return 0;
    }
    if (op == 0xc2 || op == 0xc3) {
        st_pop(st);
        uint32_t a = rstack(x, st_words(st));
        jsb_addf(&x->out, "    %s v%u\n", op == 0xc2 ? "monitor-enter" : "monitor-exit", a);
        return 0;
    }
    if (op == 0xbf) { /* athrow */
        st_pop(st);
        uint32_t a = rstack(x, st_words(st));
        jsb_addf(&x->out, "    throw v%u\n", a);
        return 0;
    }
    if (op == 0xc5) { (void)cdesc; return emit_multiarray(x, in, st); }
    return 1;
}
