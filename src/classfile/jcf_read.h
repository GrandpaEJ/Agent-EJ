#ifndef JCF_READ_H
#define JCF_READ_H

#include <stdint.h>
#include <stddef.h>

/* Parsed JVM .class file (read-only view, owned strings). */
typedef struct {
    uint8_t tag;
    uint16_t a, b;       /* u2 indices (refs, NameAndType, Class...) */
    uint32_t bits;       /* int/float payload */
    uint64_t wide;       /* long/double payload */
    char *utf;           /* tag 1 payload (UTF-8, decoded from MUTF-8) */
} jcf_cp;

typedef struct {
    uint16_t access;
    char *name, *desc;
    int has_const;
    int const_tag;       /* cp tag of the ConstantValue entry */
    uint32_t const_bits;
    uint64_t const_wide;
    char *const_str;     /* UTF-8 for String constants, or NULL */
} jcf_field;

typedef struct {
    uint32_t start, end, handler, catch_type;
} jcf_exc;

typedef struct {
    uint16_t access;
    char *name, *desc;
    int has_code;
    uint16_t max_stack, max_locals;
    uint8_t *code;
    uint32_t code_len;
    jcf_exc *excs;
    int n_exc;
} jcf_method;

typedef struct {
    uint16_t method_ref; /* MethodHandle cp index */
    uint16_t n_args;
    uint16_t *args;      /* cp indices of the bootstrap arguments */
} jcf_boot;

typedef struct {
    uint16_t access;
    char *this_name;     /* internal a/b/C */
    char *super_name;    /* internal a/b/C or NULL */
    char **ifaces;
    int n_ifaces;
    char *source;
    jcf_field *fields;
    int n_fields;
    jcf_method *methods;
    int n_methods;
    jcf_cp *cp;
    uint16_t cp_count;
    jcf_boot *boots;
    int n_boots;
} jcf_class;

#include "jcf_rd.h"

/* Structure parsers split into jcf_read.c / jcf_attrs.c. */
int jcf_parse_fields(jcf_rd *r, jcf_class *c);
int jcf_parse_methods(jcf_rd *r, jcf_class *c);
int jcf_parse_attrs(jcf_rd *r, jcf_class *c);

/* Parse a .class image. Returns 0, -1 when malformed. */
int jcf_parse(const uint8_t *data, size_t size, jcf_class *out);
void jcf_free(jcf_class *c);

/* Constant pool accessors. */
char *jcf_utf8_dup(const jcf_class *c, uint16_t idx);
const char *jcf_cp_utf8(const jcf_class *c, uint16_t idx);
const char *jcf_cp_class_name(const jcf_class *c, uint16_t idx);
uint16_t jcf_cp_member_class(const jcf_class *c, uint16_t member_idx);
const char *jcf_cp_member_name(const jcf_class *c, uint16_t member_idx);
const char *jcf_cp_member_desc(const jcf_class *c, uint16_t member_idx);
int jcf_cp_tag(const jcf_class *c, uint16_t idx);

/* Decoded instruction (jvm_decode.c). */
typedef struct {
    uint32_t off;
    uint8_t op;
    uint8_t len;
    int32_t imm;         /* local index, cp index, branch target offset, iinc idx */
    int32_t imm2;        /* iinc delta */
    int32_t def;         /* switch default offset */
    uint32_t npairs;     /* table: low/high in imm/imm2 of payload, keys/targets below */
    int32_t *keys;
    int32_t *targets;    /* absolute byte offsets */
} jvm_insn;

typedef struct {
    jvm_insn *v;
    uint32_t count, cap;
} jvm_insn_list;

int jvm_decode_all(const uint8_t *code, uint32_t len, jvm_insn_list *out);
void jvm_insn_list_free(jvm_insn_list *l);
/* Index of the instruction starting at byte offset, or -1. */
int jvm_find_insn(const jvm_insn_list *l, int32_t off);

/* jar_to_dex.c public entry lives in include/classfile.h. */
int jcf_to_smali(const jcf_class *c, void *sb);
int jvm_class_from_bytes(const uint8_t *data, size_t size, void *sb);

#endif
