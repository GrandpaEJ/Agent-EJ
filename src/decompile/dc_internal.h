#ifndef DC_INTERNAL_H
#define DC_INTERNAL_H

#include <stdint.h>
#include <stddef.h>
#include "smali_types.h"
#include "smali_parser.h"
#include "smali_pool.h"
#include "../classfile/cf_internal.h"

/* Growable output buffer. */
typedef struct {
    char *buf;
    size_t len, cap;
} dcsb;

int dcsb_add(dcsb *b, const char *fmt, ...);
void dcsb_free(dcsb *b);

/* Small string interning pool (array kind descriptors, catch types). */
typedef struct {
    char **v;
    int n, cap;
} dcpool;

int dcpool_get(dcpool *p, const char *s);
const char *dcpool_str(dcpool *p, int id);
void dcpool_free(dcpool *p);

/* Register var use bits (declared at the top of the method). */
enum { DC_U_I = 1, DC_U_J = 2, DC_U_F = 4, DC_U_D = 8, DC_U_O = 16 };

typedef struct {
    int reg, nalias;
    int alias[8];
    char cls[400];   /* internal class name (a/b/C) */
} dcpendnew;

#define DC_ARR_TOP 0xFFFFu

typedef struct {
    smali_method_def_t *m;
    smali_class_def_t *cls;
    uint32_t regs, ins_count;
    int is_static, is_ctor, is_clinit;
    const char *sig;
    uint32_t this_reg;
    uint32_t n_ins;
    int32_t *real_of;      /* [n_ins+1] real index, -1 for payloads */
    uint32_t *orig;        /* [n_real] raw insn index */
    uint32_t n_real;
    uint8_t *kind;         /* [n_ins*regs] cf kinds at instruction entry */
    uint16_t *arr;         /* [n_ins*regs] pool id of array descriptor */
    int32_t *exc_id;       /* [n_ins] pool id of catch type for handler insns */
    uint8_t *used;         /* [regs] DC_U_* bits */
    dcpool pool;
    cf_x cfx;               /* shared kinds dataflow (cf_types_run) */
    /* basic blocks over real indices */
    int nb;
    uint32_t *bstart, *bend;
    int32_t *rblock;       /* [n_real] block id */
    /* output */
    dcsb body;             /* statements / cases */
    dcsb pre;              /* param init statements (outside the state switch) */
    dcsb ctorb;            /* hoisted super()/this() call of a branched ctor */
    int ctor_hoist;        /* ctor call is the first insn of block 0, no back edge */
    int hoist_next;        /* next emitted ctor call goes to ctorb */
    char pend_expr[2048];
    char pend_desc[512];
    int pend_kind;         /* CF_T_* of pending call result, 0 = none */
    int pend_call;         /* 1 = expression is a valid statement when unused */
    dcpendnew pendnew[8];
    int npendnew;
    int err;
    char errmsg[160];
    int tmp;
} dcm;

/* dc_util.c */
const char *dc_jtype(const char *desc, char *buf, size_t cap);
const char *dc_jname(const char *internal, char *buf, size_t cap);
const char *dc_ident(const char *name, char *buf, size_t cap);
void dc_escape(dcsb *b, const char *s);
char dc_kind_suffix(int cfkind);
const char *dc_vref(dcm *x, uint32_t reg, int cfkind, char *buf, size_t cap);
const char *dc_jtype_of_class(const char *internal, char *buf, size_t cap);

/* dc_analyze.c */
int32_t dc_label_off(const smali_method_def_t *m, const char *name);
int32_t dc_label_real(dcm *x, const char *name);
int32_t dc_label_orig(dcm *x, const char *name);
int dc_analyze(dcm *x);
void dc_free_dcm(dcm *x);
int dc_arrtype_run(dcm *x);
const char *dc_arr_desc(dcm *x, uint32_t raw_insn, uint32_t reg);

/* dc_types.c */
void dc_val(dcm *x, uint32_t reg, const char *desc, char *out, size_t cap);
void dc_store(dcm *x, uint32_t reg, const char *desc, const char *expr);
void dc_expr_stmt(dcm *x, const char *expr, const char *desc);

/* dc_insn*.c: return 0 handled, 1 unsupported, -1 error */
int dc_emit_insn(dcm *x, uint32_t ri);
int dc_emit_math(dcm *x, uint32_t ri);
int dc_emit_mem(dcm *x, uint32_t ri);
int dc_emit_call(dcm *x, uint32_t ri);
int dc_array_insn(dcm *x, uint32_t ri);
int dc_pendnew_alias(dcm *x, uint32_t from, uint32_t to);
int dc_pendnew_push(dcm *x, uint32_t reg, const char *internal);
int dc_emit_move_result(dcm *x, uint32_t ri);
void dc_pending_flush(dcm *x);
void dc_pendnew_clear(dcm *x);
int dc_pendnew_take(dcm *x, uint32_t reg, char *cls, size_t cap, int *aliases, int *nalias);

/* dc_method.c */
int dc_method_emit(dcm *x, dcsb *out, const char *class_simple,
                   int *unsupported);
void dc_emit_param_init(dcm *x);
int dc_emit_blocks(dcm *x);
int dc_emit_term(dcm *x, uint32_t b, uint32_t ri);
int dc_is_branch(uint8_t op);
void dc_fail(dcm *x, const char *fmt, ...);

/* dc_class.c */
typedef struct {
    smali_class_def_t *c;
    const char *simple;      /* top level class name (may include $) */
    const char *package;     /* dotted, "" for default */
    int n_methods, n_skipped_methods;
} dc_class;

/* dc_class_head.c */
void dc_split_class(const char *internal, char *simple, size_t scap,
                    char *pkg, size_t pcap);
void dc_emit_head(dcsb *src, smali_class_def_t *c, const char *simple,
                  const char *pkg, int is_iface, int is_enum);
int dc_class_relpath(const char *descriptor, char *out, size_t cap);

/* dc_image.c */
int dc_decompile_image(const uint8_t *buf, size_t sz, const char *out_dir,
                       int *ncls, int *nskipc, int *nmet, int *nskipm);

/* dc_enum.c */
int dc_is_enum(const smali_class_def_t *c);
int dc_enum_is_const(const smali_field_def_t *f);
int dc_enum_skip_method(const smali_method_def_t *m);
void dc_enum_constants(const smali_class_def_t *c, dcsb *out);

/* Returns malloc'd Java source, or NULL when the class is not supported. */
char *dc_class_source(smali_class_def_t *c, int *n_methods,
                      int *n_skipped_methods, char *why, size_t whycap);
int dc_write_class_file(const char *out_dir, const char *relpath,
                        const char *source, size_t len);

#endif
