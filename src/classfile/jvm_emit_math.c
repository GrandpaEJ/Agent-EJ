#include "jvm_emit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t op;
    const char *mn;
    uint8_t kind;     /* operand / result kind */
} binentry;

static const binentry BIN_table[] = {
    { 0x60, "add-int", JK_INT }, { 0x61, "add-long", JK_LONG },
    { 0x62, "add-float", JK_FLOAT }, { 0x63, "add-double", JK_DOUBLE },
    { 0x64, "sub-int", JK_INT }, { 0x65, "sub-long", JK_LONG },
    { 0x66, "sub-float", JK_FLOAT }, { 0x67, "sub-double", JK_DOUBLE },
    { 0x68, "mul-int", JK_INT }, { 0x69, "mul-long", JK_LONG },
    { 0x6a, "mul-float", JK_FLOAT }, { 0x6b, "mul-double", JK_DOUBLE },
    { 0x6c, "div-int", JK_INT }, { 0x6d, "div-long", JK_LONG },
    { 0x6e, "div-float", JK_FLOAT }, { 0x6f, "div-double", JK_DOUBLE },
    { 0x70, "rem-int", JK_INT }, { 0x71, "rem-long", JK_LONG },
    { 0x72, "rem-float", JK_FLOAT }, { 0x73, "rem-double", JK_DOUBLE },
    { 0x78, "shl-int", JK_INT }, { 0x79, "shl-long", JK_LONG },
    { 0x7a, "shr-int", JK_INT }, { 0x7b, "shr-long", JK_LONG },
    { 0x7c, "ushr-int", JK_INT }, { 0x7d, "ushr-long", JK_LONG },
    { 0x7e, "and-int", JK_INT }, { 0x7f, "and-long", JK_LONG },
    { 0x80, "or-int", JK_INT }, { 0x81, "or-long", JK_LONG },
    { 0x82, "xor-int", JK_INT }, { 0x83, "xor-long", JK_LONG },
};

static const char *UNOPS[4] = { "neg-int", "neg-long", "neg-float", "neg-double" };
static const uint8_t UNOP_KIND[4] = { JK_INT, JK_LONG, JK_FLOAT, JK_DOUBLE };

static const char *CONVS[15] = {
    "int-to-long", "int-to-float", "int-to-double",
    "long-to-int", "long-to-float", "long-to-double",
    "float-to-int", "float-to-long", "float-to-double",
    "double-to-int", "double-to-long", "double-to-float",
    "int-to-byte", "int-to-char", "int-to-short"
};
static const uint8_t CONV_DST[15] = {
    JK_LONG, JK_FLOAT, JK_DOUBLE, JK_INT, JK_FLOAT, JK_DOUBLE,
    JK_INT, JK_LONG, JK_DOUBLE, JK_INT, JK_LONG, JK_FLOAT,
    JK_INT, JK_INT, JK_INT
};

/* Pops two operands and emits `mn vDst, vA, vB` writing the result back into
 * the lower operand's register (the new stack top). */
static int emit_bin(jctx *x, jstate *st, const char *mn, uint8_t kb, uint8_t kr)
{
    st_pop(st); /* b */
    uint32_t rb = rstack(x, st_words(st));
    st_pop(st); /* a */
    uint32_t ra = rstack(x, st_words(st));
    jsb_addf(&x->out, "    %s v%u, v%u, v%u\n", mn, ra, ra, rb);
    st_push(st, kr);
    (void)kb;
    return 0;
}

static int emit_cmp_op(jctx *x, jstate *st, const char *mn, uint8_t kind)
{
    st_pop(st);
    uint32_t rb = rstack(x, st_words(st));
    st_pop(st);
    uint32_t ra = rstack(x, st_words(st));
    jsb_addf(&x->out, "    %s v%u, v%u, v%u\n", mn, ra, ra, rb);
    st_push(st, JK_INT);
    (void)kind;
    return 0;
}

int jvm_emit_math(jctx *x, int idx, jstate *st)
{
    const jvm_insn *in = &x->il.v[idx];
    uint8_t op = in->op;

    if (op >= 0x60 && op <= 0x83) {
        for (size_t i = 0; i < sizeof(BIN_table) / sizeof(BIN_table[0]); i++) {
            if (BIN_table[i].op != op) continue;
            uint8_t k = BIN_table[i].kind;
            if (op == 0x79 || op == 0x7b || op == 0x7d) {
                /* long shift: (long, int) -> long; second popped operand is int */
                st_pop(st);
                uint32_t rb = rstack(x, st_words(st));
                st_pop(st);
                uint32_t ra = rstack(x, st_words(st));
                jsb_addf(&x->out, "    %s v%u, v%u, v%u\n", BIN_table[i].mn, ra, ra, rb);
                st_push(st, k);
                return 0;
            }
            return emit_bin(x, st, BIN_table[i].mn, k, k);
        }
        return 1;
    }
    if (op >= 0x74 && op <= 0x77) {
        int n = op - 0x74;
        st_pop(st);
        uint32_t ra = rstack(x, st_words(st));
        jsb_addf(&x->out, "    %s v%u, v%u\n", UNOPS[n], ra, ra);
        st_push(st, UNOP_KIND[n]);
        return 0;
    }
    if (op == 0x84) { /* iinc */
        uint32_t r = rlocal(x, in->imm);
        if (in->imm2 >= -128 && in->imm2 <= 127)
            jsb_addf(&x->out, "    add-int/lit8 v%u, v%u, %d\n", r, r, in->imm2);
        else
            jsb_addf(&x->out, "    add-int/lit16 v%u, v%u, %d\n", r, r, in->imm2);
        return 0;
    }
    if (op >= 0x85 && op <= 0x93) {
        int n = op - 0x85;
        st_pop(st);
        uint32_t ra = rstack(x, st_words(st));
        jsb_addf(&x->out, "    %s v%u, v%u\n", CONVS[n], ra, ra);
        st_push(st, CONV_DST[n]);
        return 0;
    }
    if (op >= 0x94 && op <= 0x98) {
        switch (op) {
        case 0x94: return emit_cmp_op(x, st, "cmp-long", JK_LONG);
        case 0x95: return emit_cmp_op(x, st, "cmpl-float", JK_FLOAT);
        case 0x96: return emit_cmp_op(x, st, "cmpg-float", JK_FLOAT);
        case 0x97: return emit_cmp_op(x, st, "cmpl-double", JK_DOUBLE);
        default: return emit_cmp_op(x, st, "cmpg-double", JK_DOUBLE);
        }
    }
    return 1;
}
