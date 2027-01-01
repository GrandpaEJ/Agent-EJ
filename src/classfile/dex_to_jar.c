#include "classfile.h"
#include "cf_internal.h"
#include "formats.h"
#include "smali_parser.h"
#include "smali_pool.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char cf_err_buf[256];

const char *cf_last_error(void) { return cf_err_buf; }

static void set_err(const char *msg)
{
    snprintf(cf_err_buf, sizeof(cf_err_buf), "%s", msg ? msg : "");
}

#define FIELD_FLAG_MASK (0x0001u|0x0002u|0x0004u|0x0008u|0x0010u|0x0040u|0x0080u|0x1000u|0x4000u)

static void fill_const(const smali_field_def_t *f, cf_field_spec *out)
{
    if (!f->has_init_value || !(f->access_flags & 0x0008u)) return;
    switch (f->value_type) {
    case VALUE_TYPE_BYTE: case VALUE_TYPE_SHORT: case VALUE_TYPE_CHAR:
    case VALUE_TYPE_INT: case VALUE_TYPE_BOOL:
        out->has_const = 1; out->const_kind = CF_T_INT; out->const_int = f->value_int;
        break;
    case VALUE_TYPE_LONG:
        out->has_const = 1; out->const_kind = CF_T_LONG;
        out->const_wide = (uint64_t)f->value_int;
        break;
    case VALUE_TYPE_FLOAT: {
        float fv = (float)f->value_double;
        uint32_t bits;
        memcpy(&bits, &fv, sizeof(bits));
        out->has_const = 1; out->const_kind = CF_T_FLOAT; out->const_int = (int64_t)(uint32_t)bits;
        break;
    }
    case VALUE_TYPE_DOUBLE: {
        double dv = f->value_double;
        uint64_t bits;
        memcpy(&bits, &dv, sizeof(bits));
        out->has_const = 1; out->const_kind = CF_T_DOUBLE; out->const_wide = bits;
        break;
    }
    case VALUE_TYPE_STRING:
        out->has_const = 1; out->const_kind = CF_T_OBJ;
        out->const_str = f->value_str;
        break;
    default:
        break;
    }
}

static int spec_from_class(cf_cp *cp, smali_class_def_t *c, cf_buf *out)
{
    cf_class_spec spec;
    memset(&spec, 0, sizeof(spec));
    char this_name[512];
    if (cf_desc_to_internal(c->descriptor, this_name, sizeof(this_name)) != 0) return -1;
    spec.access = (uint16_t)(c->access_flags & (0x0001u|0x0010u|0x0020u|0x0200u|0x0400u|0x1000u|0x2000u|0x4000u));
    spec.name = this_name;
    char super_name[512];
    spec.super = NULL;
    if (c->super_class && cf_desc_to_internal(c->super_class, super_name, sizeof(super_name)) == 0)
        spec.super = super_name;
    spec.source_file = c->source_file;
    spec.n_ifaces = (int)c->interface_count;
    spec.ifaces = malloc(sizeof(char *) * (c->interface_count ? c->interface_count : 1));
    if (!spec.ifaces) return -1;
    for (uint32_t i = 0; i < c->interface_count; i++) {
        char buf[512];
        cf_desc_to_internal(c->interfaces[i], buf, sizeof(buf));
        spec.ifaces[i] = strdup(buf);
    }

    uint32_t nf = c->static_field_count + c->instance_field_count;
    spec.fields = calloc(nf ? nf : 1, sizeof(*spec.fields));
    if (!spec.fields) return -1;
    uint32_t fi = 0;
    for (uint32_t i = 0; i < c->static_field_count; i++) {
        smali_field_def_t *f = &c->static_fields[i];
        spec.fields[fi].access = (uint16_t)(f->access_flags & FIELD_FLAG_MASK);
        spec.fields[fi].name = f->name;
        spec.fields[fi].desc = f->type;
        fill_const(f, &spec.fields[fi]);
        if (spec.fields[fi].has_const && spec.fields[fi].const_kind == CF_T_OBJ) {
            char *u = cf_unquote_smali(spec.fields[fi].const_str);
            spec.fields[fi].const_str = u;
        }
        fi++;
    }
    for (uint32_t i = 0; i < c->instance_field_count; i++) {
        smali_field_def_t *f = &c->instance_fields[i];
        spec.fields[fi].access = (uint16_t)(f->access_flags & FIELD_FLAG_MASK);
        spec.fields[fi].name = f->name;
        spec.fields[fi].desc = f->type;
        fi++;
    }
    spec.n_fields = (int)nf;

    uint32_t nm = c->direct_method_count + c->virtual_method_count;
    spec.methods = calloc(nm ? nm : 1, sizeof(*spec.methods));
    if (!spec.methods) return -1;
    int mi = 0;
    for (int pass = 0; pass < 2; pass++) {
        smali_method_def_t *list = pass == 0 ? c->direct_methods : c->virtual_methods;
        uint32_t count = pass == 0 ? c->direct_method_count : c->virtual_method_count;
        for (uint32_t i = 0; i < count; i++) {
            if (cf_translate_method(cp, &list[i], &spec.methods[mi]) != 0) {
                /* A non-abstract method without a body would be a corrupt
                 * class file, so reject the whole class instead. */
                if (getenv("EJ_CF_DEBUG"))
                    fprintf(stderr, "cf: class %s skipped: method %s%s failed\n",
                            spec.name ? spec.name : "?", list[i].name,
                            list[i].signature ? list[i].signature : "()V");
                set_err("method translation failed");
                goto fail;
            }
            mi++;
        }
    }
    spec.n_methods = mi;

    int rc = cf_write_class(cp, &spec, out);
    for (int i = 0; i < spec.n_methods; i++) cf_method_spec_free(&spec.methods[i]);
    free(spec.methods);
    for (uint32_t i = 0; i < c->static_field_count && i < nf; i++) {
        if (spec.fields[i].has_const && spec.fields[i].const_kind == CF_T_OBJ &&
            spec.fields[i].const_str)
            free((char *)spec.fields[i].const_str);
    }
    free(spec.fields);
    for (int i = 0; i < spec.n_ifaces; i++) free((char *)spec.ifaces[i]);
    free(spec.ifaces);
    return rc;
fail:
    for (int i = 0; i < spec.n_methods; i++) cf_method_spec_free(&spec.methods[i]);
    free(spec.methods);
    for (uint32_t i = 0; i < c->static_field_count && i < nf; i++) {
        if (spec.fields[i].has_const && spec.fields[i].const_kind == CF_T_OBJ &&
            spec.fields[i].const_str)
            free((char *)spec.fields[i].const_str);
    }
    free(spec.fields);
    for (int i = 0; i < spec.n_ifaces; i++) free((char *)spec.ifaces[i]);
    free(spec.ifaces);
    return -1;
}

int dex_to_jar_add_zip(void *zw, const uint8_t *dex, size_t size,
                       int *classes_out, int *skipped_out)
{
    if (!zw || !dex || size == 0) { set_err("bad zip writer or dex"); return -1; }
    dex_ctx *d = dex_parse(dex, size);
    if (!d) { set_err("invalid DEX image"); return -1; }
    uint32_t n = dex_class_count(d);
    int written = 0, skipped = 0;
    for (uint32_t i = 0; i < n; i++) {
        char *smali = dex_to_smali_class(d, i);
        if (!smali) { skipped++; continue; }
        smali_ctx_def_t sc;
        memset(&sc, 0, sizeof(sc));
        if (parse_smali_file_content(&sc, smali) != 0 || sc.class_count == 0) {
            smali_ctx_free(&sc);
            free(smali);
            skipped++;
            continue;
        }
        char internal[512];
        char entry[600];
        int have_name = cf_desc_to_internal(sc.classes[0].descriptor, internal, sizeof(internal)) == 0;
        cf_cp cp;
        cf_cp_init(&cp);
        cf_buf cls;
        memset(&cls, 0, sizeof(cls));
        int rc = have_name ? spec_from_class(&cp, &sc.classes[0], &cls) : -1;
        cf_cp_free(&cp);
        smali_ctx_free(&sc);
        free(smali);
        if (rc != 0 || cls.len == 0) { cf_buf_free(&cls); skipped++; continue; }
        snprintf(entry, sizeof(entry), "%s.class", internal);
        if (zip_writer_add((zip_writer *)zw, entry, cls.data, cls.len, 1, 0) != 0) {
            cf_buf_free(&cls);
            set_err("zip writer rejected a class entry");
            dex_free(d);
            return -1;
        }
        cf_buf_free(&cls);
        written++;
    }
    dex_free(d);
    if (classes_out) *classes_out = written;
    if (skipped_out) *skipped_out = skipped;
    return written > 0 || n == 0 ? 0 : -1;
}

int dex_to_jar_mem(const uint8_t *dex, size_t size, const char *out_jar)
{
    if (!out_jar) { set_err("missing output path"); return -1; }
    zip_writer *zw = zip_writer_open(out_jar);
    if (!zw) { set_err("cannot create output jar"); return -1; }
    int rc = dex_to_jar_add_zip(zw, dex, size, NULL, NULL);
    if (zip_writer_close(zw) != 0) rc = -1;
    return rc;
}

int dex_to_jar(const char *dex_path, const char *out_jar)
{
    if (!dex_path) { set_err("missing dex path"); return -1; }
    FILE *fp = fopen(dex_path, "rb");
    if (!fp) { set_err("cannot open dex file"); return -1; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 512L * 1024 * 1024) { fclose(fp); set_err("bad dex size"); return -1; }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) { fclose(fp); set_err("out of memory"); return -1; }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) { free(buf); set_err("short read"); return -1; }
    int rc = dex_to_jar_mem(buf, got, out_jar);
    free(buf);
    return rc;
}
