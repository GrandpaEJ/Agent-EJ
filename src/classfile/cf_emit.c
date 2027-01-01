#include "cf_internal.h"
#include <string.h>

/* JVM class file access flags we keep from DEX flags (the numeric values for
 * public/private/final/super/interface/abstract/synthetic/annotation/enum,
 * and for methods and fields, are identical in both formats). */
#define ACC_SUPER 0x0020u
#define ACC_INTERFACE 0x0200u
#define ACC_ICONST_STR 0x0100u /* unused helper marker */

static int emit_attr(cf_buf *out, uint16_t name_idx, const uint8_t *body, size_t len)
{
    if (cf_buf_u2(out, name_idx) != 0) return -1;
    if (cf_buf_u4(out, (uint32_t)len) != 0) return -1;
    return cf_buf_bytes(out, body, len);
}

static uint16_t field_const_index(cf_cp *cp, const cf_field_spec *f)
{
    switch (f->const_kind) {
    case CF_T_INT: return cf_cp_int(cp, (int32_t)f->const_int);
    case CF_T_FLOAT: return cf_cp_float_bits(cp, (uint32_t)f->const_int);
    case CF_T_LONG: return cf_cp_long(cp, (int64_t)f->const_wide);
    case CF_T_DOUBLE: return cf_cp_double_bits(cp, f->const_wide);
    case CF_T_OBJ: return f->const_str ? cf_cp_string(cp, f->const_str) : 0;
    default: return 0;
    }
}

static int emit_fields(cf_cp *cp, const cf_class_spec *spec, cf_buf *out)
{
    if (cf_buf_u2(out, (uint16_t)spec->n_fields) != 0) return -1;
    uint16_t cv_name = cf_cp_utf8(cp, "ConstantValue");
    for (int i = 0; i < spec->n_fields; i++) {
        const cf_field_spec *f = &spec->fields[i];
        uint16_t name = cf_cp_utf8(cp, f->name);
        uint16_t desc = cf_cp_utf8(cp, f->desc);
        if (!name || !desc) return -1;
        if (cf_buf_u2(out, f->access) != 0) return -1;
        if (cf_buf_u2(out, name) != 0) return -1;
        if (cf_buf_u2(out, desc) != 0) return -1;
        uint16_t cidx = f->has_const ? field_const_index(cp, f) : 0;
        if (cidx) {
            if (cf_buf_u2(out, 1) != 0) return -1;
            if (cf_buf_u2(out, cv_name) != 0) return -1;
            if (cf_buf_u4(out, 2) != 0) return -1;
            if (cf_buf_u2(out, cidx) != 0) return -1;
        } else if (cf_buf_u2(out, 0) != 0) return -1;
    }
    return 0;
}

static int emit_code_attr(cf_cp *cp, const cf_method_spec *m, cf_buf *out)
{
    uint16_t code_name = cf_cp_utf8(cp, "Code");
    cf_buf body;
    memset(&body, 0, sizeof(body));
    int rc = -1;
    if (cf_buf_u2(&body, m->max_stack) != 0) goto done;
    if (cf_buf_u2(&body, m->max_locals) != 0) goto done;
    if (cf_buf_u4(&body, (uint32_t)m->code_len) != 0) goto done;
    if (cf_buf_bytes(&body, m->code, m->code_len) != 0) goto done;
    if (cf_buf_u2(&body, (uint16_t)m->n_exc) != 0) goto done;
    for (int i = 0; i < m->n_exc; i++) {
        if (cf_buf_u2(&body, m->excs[i].start_pc) != 0) goto done;
        if (cf_buf_u2(&body, m->excs[i].end_pc) != 0) goto done;
        if (cf_buf_u2(&body, m->excs[i].handler_pc) != 0) goto done;
        if (cf_buf_u2(&body, m->excs[i].catch_type) != 0) goto done;
    }
    if (cf_buf_u2(&body, 0) != 0) goto done; /* no Code sub-attributes */
    rc = emit_attr(out, code_name, body.data, body.len);
done:
    cf_buf_free(&body);
    return rc;
}

static int emit_methods(cf_cp *cp, const cf_class_spec *spec, cf_buf *out)
{
    if (cf_buf_u2(out, (uint16_t)spec->n_methods) != 0) return -1;
    for (int i = 0; i < spec->n_methods; i++) {
        const cf_method_spec *m = &spec->methods[i];
        uint16_t name = cf_cp_utf8(cp, m->name);
        uint16_t desc = cf_cp_utf8(cp, m->desc);
        if (!name || !desc) return -1;
        if (cf_buf_u2(out, m->access) != 0) return -1;
        if (cf_buf_u2(out, name) != 0) return -1;
        if (cf_buf_u2(out, desc) != 0) return -1;
        if (!m->has_code) {
            if (cf_buf_u2(out, 0) != 0) return -1;
            continue;
        }
        if (cf_buf_u2(out, 1) != 0) return -1;
        if (emit_code_attr(cp, m, out) != 0) return -1;
    }
    return 0;
}

int cf_write_class(cf_cp *cp, const cf_class_spec *spec, cf_buf *out)
{
    uint16_t this_idx = cf_cp_class(cp, spec->name);
    uint16_t super_idx = spec->super ? cf_cp_class(cp, spec->super) : 0;
    uint16_t src_idx = spec->source_file ? cf_cp_utf8(cp, spec->source_file) : 0;
    uint16_t src_name = src_idx ? cf_cp_utf8(cp, "SourceFile") : 0;
    if (!this_idx) return -1;

    /* Everything the classfile references must be interned before the constant
     * pool is serialised below: fields, methods, attribute names. */
    cf_cp_utf8(cp, "Code");
    cf_cp_utf8(cp, "ConstantValue");
    for (int i = 0; i < spec->n_ifaces; i++)
        if (!cf_cp_class(cp, spec->ifaces[i])) return -1;
    for (int i = 0; i < spec->n_fields; i++) {
        if (!cf_cp_utf8(cp, spec->fields[i].name) || !cf_cp_utf8(cp, spec->fields[i].desc))
            return -1;
        if (spec->fields[i].has_const && field_const_index(cp, &spec->fields[i]) == 0) return -1;
    }
    for (int i = 0; i < spec->n_methods; i++) {
        if (!cf_cp_utf8(cp, spec->methods[i].name) || !cf_cp_utf8(cp, spec->methods[i].desc))
            return -1;
    }

    if (cf_buf_u4(out, 0xCAFEBABEu) != 0) return -1;
    if (cf_buf_u2(out, 0) != 0) return -1; /* minor */
    if (cf_buf_u2(out, 49) != 0) return -1; /* major: Java 5, no StackMapTable */
    if (cf_cp_write(cp, out) != 0) return -1;
    uint16_t access = spec->access;
    if (!(access & ACC_INTERFACE)) access |= ACC_SUPER;
    if (cf_buf_u2(out, access) != 0) return -1;
    if (cf_buf_u2(out, this_idx) != 0) return -1;
    if (cf_buf_u2(out, super_idx) != 0) return -1;
    if (cf_buf_u2(out, (uint16_t)spec->n_ifaces) != 0) return -1;
    for (int i = 0; i < spec->n_ifaces; i++) {
        uint16_t idx = cf_cp_class(cp, spec->ifaces[i]);
        if (!idx || cf_buf_u2(out, idx) != 0) return -1;
    }
    if (emit_fields(cp, spec, out) != 0) return -1;
    if (emit_methods(cp, spec, out) != 0) return -1;
    if (src_idx) {
        if (cf_buf_u2(out, 1) != 0) return -1;
        if (cf_buf_u2(out, src_name) != 0) return -1;
        if (cf_buf_u4(out, 2) != 0) return -1;
        if (cf_buf_u2(out, src_idx) != 0) return -1;
    } else if (cf_buf_u2(out, 0) != 0) {
        return -1;
    }
    (void)ACC_ICONST_STR;
    return 0;
}
