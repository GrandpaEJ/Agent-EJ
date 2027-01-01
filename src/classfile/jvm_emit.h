#ifndef JVM_EMIT_H
#define JVM_EMIT_H

#include "jcf_read.h"
#include <stdint.h>
#include <stddef.h>

enum { JK_INT = 1, JK_FLOAT, JK_LONG, JK_DOUBLE, JK_OBJ, JK_EXC };

#define JST_MAX 64

typedef struct {
    int n;
    uint8_t k[JST_MAX];
} jstate;

typedef struct {
    char *buf;
    size_t len, cap;
} jsb;

typedef struct {
    const jcf_class *c;
    const jcf_method *m;
    jvm_insn_list il;
    int max_locals, max_stack, ins_slots, stk_base, regs, scratch;
    int stk_words;           /* words reserved for the operand stack */
    int32_t *lab;            /* [count] label id per instruction, -1 none */
    jstate *sv;              /* [count] saved states */
    int *sv_valid;
    jsb out;                 /* method body smali */
    jsb pay;                 /* switch payload smali appended at the end */
    int nlab;                /* label id counter */
    int end_lab;             /* label id for the code end (catch ranges) */
    int err;
} jctx;

/* jsb helpers (jvm_state.c) */
int jsb_addf(jsb *b, const char *fmt, ...);
void jsb_free(jsb *b);

int jk_width(uint8_t k);
int st_words(const jstate *s);
int st_pop(jstate *s);
void st_push(jstate *s, uint8_t k);
int desc_kind(const char *d);

uint32_t rlocal(jctx *x, int slot);
uint32_t rstack(jctx *x, int word);
int label_for(jctx *x, int insn_idx);
int label_for_offset(jctx *x, int32_t off);
void save_state(jctx *x, int insn_idx, const jstate *s);
void emit_move(jctx *x, uint8_t kind, uint32_t dst, uint32_t src);
void emit_move_kind(jctx *x, uint8_t kind, uint32_t dst, uint32_t src);

int jvm_emit_opcode(jctx *x, int idx, jstate *st);
int jvm_emit_simple(jctx *x, int idx, jstate *st);
int jvm_emit_flow(jctx *x, int idx, jstate *st);
void jcf_access_tokens(uint16_t access, const char *name, int is_method, jsb *b);
int jvm_method_to_smali(const jcf_class *c, const jcf_method *m, jsb *out);
int jvm_emit_math(jctx *x, int idx, jstate *st);
int jvm_emit_ref(jctx *x, int idx, jstate *st);
int jvm_emit_invoke_op(jctx *x, const jvm_insn *in, jstate *st);
int jvm_emit_indy_op(jctx *x, const jvm_insn *in, jstate *st);

#endif
