#ifndef CF_INTERNAL_H
#define CF_INTERNAL_H

#include <stdint.h>
#include <stddef.h>
#include "cf_buf.h"
#include "cf_cp.h"
#include "smali_types.h"

/* Register value categories used by the smali -> JVM bytecode translator. */
enum {
    CF_T_UNK = 0,
    CF_T_INT,
    CF_T_FLOAT,
    CF_T_LONG,
    CF_T_DOUBLE,
    CF_T_OBJ,
    CF_T_NULL
};

typedef struct {
    uint16_t access;
    const char *name;
    const char *desc;
    int has_const;
    int const_kind;      /* CF_T_INT/FLOAT/LONG/DOUBLE/OBJ(STRING)/NULL */
    int64_t const_int;
    uint64_t const_wide;
    const char *const_str;
} cf_field_spec;

typedef struct {
    uint16_t start_pc, end_pc, handler_pc, catch_type;
} cf_exc_spec;

typedef struct {
    uint16_t access;
    const char *name;
    const char *desc;
    int has_code;
    uint16_t max_stack;
    uint16_t max_locals;
    uint8_t *code;
    size_t code_len;
    cf_exc_spec *excs;
    int n_exc;
} cf_method_spec;

typedef struct {
    uint16_t access;
    const char *name;        /* internal name, a/b/C */
    const char *super;
    const char *source_file;
    const char **ifaces;
    int n_ifaces;
    cf_field_spec *fields;
    int n_fields;
    cf_method_spec *methods;
    int n_methods;
} cf_class_spec;

/* cf_emit.c */
int cf_write_class(cf_cp *cp, const cf_class_spec *spec, cf_buf *out);

/* Translation context shared by cf_method.c / cf_emitj.c / cf_ops*.c. */
typedef struct {
    size_t pos;
    uint32_t target;
    uint32_t base;
} cf_fix32;

typedef struct {
    size_t pos;
    uint32_t target;
    uint32_t base;
} cf_fix16;

typedef struct {
    cf_cp *cp;
    smali_method_def_t *m;
    uint32_t regs;
    uint32_t ins_count;
    uint32_t param_base;
    int is_static;
    uint8_t *types;          /* [regs] current register kinds */
    uint8_t *state;          /* [insns*regs] per-instruction entry kinds (cf_flowtype) */
    uint8_t *arr_elem;       /* [regs] element descriptor char of created arrays */
    int32_t *slot;           /* [regs] JVM local slot of each dex register */
    uint16_t res_slot;       /* temp slot(s) for invoke results */
    uint16_t max_locals;
    cf_buf code;
    uint32_t *insn_off;      /* [insns_count] code offset of each instruction */
    int *handler_start;      /* [insns_count] 1 when a catch handler begins here */
    cf_fix16 *fix16;
    int n_fix16, cap_fix16;
    cf_fix32 *fix32;
    int n_fix32, cap_fix32;
    uint32_t cur;
    int ret_kind;
    int ret_wide;
    int error;
} cf_x;

int cf_types_run(cf_x *x);
int cf_emit_insn(cf_x *x, const smali_insn_t *ins);
int cf_emit_move_const(cf_x *x, const smali_insn_t *ins);
int cf_emit_math(cf_x *x, const smali_insn_t *ins);
int cf_emit_mem(cf_x *x, const smali_insn_t *ins);
int cf_emit_call(cf_x *x, const smali_insn_t *ins);
int cf_emit_flow(cf_x *x, const smali_insn_t *ins);
int cf_emit_object(cf_x *x, const smali_insn_t *ins);
int cf_emit_fill_array(cf_x *x, const smali_insn_t *ins, uint32_t a);

/* cf_emitj.c low-level writers */
int cf_e1(cf_x *x, uint8_t v);
int cf_e2(cf_x *x, uint16_t v);
int cf_e4(cf_x *x, uint32_t v);
int cf_load_kind(cf_x *x, int kind, uint32_t reg);
int cf_store_kind(cf_x *x, int kind, uint32_t reg);
int cf_load_slot(cf_x *x, int kind, uint32_t slot);
int cf_store_slot(cf_x *x, int kind, uint32_t slot);
int cf_ldc(cf_x *x, uint16_t cp_idx);
int cf_ldc2(cf_x *x, uint16_t cp_idx);
int cf_fix16_add(cf_x *x, size_t pos, uint32_t target_insn, uint32_t base);
int cf_fix32_add(cf_x *x, size_t pos, uint32_t target_insn, uint32_t base);
int cf_push_int(cf_x *x, int32_t v);
int cf_push_long(cf_x *x, int64_t v);
int cf_push_float_bits(cf_x *x, uint32_t bits);
int cf_push_double_bits(cf_x *x, uint64_t bits);
int cf_kind_of(cf_x *x, uint32_t reg);
int cf_label_insn(cf_x *x, const char *name, uint32_t *out);
int cf_desc_to_internal(const char *desc, char *out, size_t cap);
char *cf_unquote_smali(const char *raw);

/* cf_types.c */
uint32_t cf_reg(uint32_t raw, uint32_t regs, uint32_t ins_count);
int cf_desc_kind(const char *d, int *wide, const char **next);
int cf_sig_ret_kind(const char *sig, int *wide);
int cf_parse_field_ref(const char *ref, char *cls, size_t csz,
                       char *name, size_t nsz, char *desc, size_t dsz);
int cf_parse_method_ref(const char *ref, char *cls, size_t csz,
                        char *name, size_t nsz, char *desc, size_t dsz);
int cf_desc_arg_kind(const char *sig, uint32_t index, int *out_wide);
int cf_insn_use_kind(const smali_insn_t *ins, uint32_t reg, uint32_t regs,
                     uint32_t ins_count, const char *method_sig, int *is_write);
int cf_lookahead_kind(const smali_method_def_t *m, uint32_t from, uint32_t reg,
                      uint32_t regs, uint32_t ins_count);
int cf_unop_src_kind(uint8_t op);
int cf_unop_dst_kind(uint8_t op);
int cf_binop_kind(uint8_t op);
int cf_invoke_reg_at(const smali_insn_t *ins, uint32_t idx, uint32_t regs,
                     uint32_t ins_count, uint32_t *out);
uint32_t cf_invoke_reg_count(const smali_insn_t *ins);

/* cf_method.c */
int cf_translate_method(cf_cp *cp, smali_method_def_t *m, cf_method_spec *out);
void cf_method_spec_free(cf_method_spec *m);

#endif
