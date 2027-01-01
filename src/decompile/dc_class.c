#include "dc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void fmods(uint32_t acc, int is_iface, char *buf, size_t cap)
{
    static const struct { uint32_t bit; const char *name; } M[] = {
        { 0x0001, "public" }, { 0x0002, "private" }, { 0x0004, "protected" },
        { 0x0008, "static" }, { 0x0010, "final" }, { 0x0040, "volatile" },
        { 0x0080, "transient" }
    };
    buf[0] = '\0';
    size_t l = 0;
    if (is_iface) {
        l += (size_t)snprintf(buf + l, cap - l, "public static final ");
        return;
    }
    for (size_t i = 0; i < sizeof(M) / sizeof(M[0]); i++) {
        if (!(acc & M[i].bit)) continue;
        int n = snprintf(buf + l, cap - l, "%s ", M[i].name);
        if (n > 0 && (size_t)n < cap - l) l += (size_t)n;
    }
}

static int emit_field(dcsb *src, const smali_field_def_t *f, int is_iface)
{
    if (f->access_flags & 0x1000) return 0; /* synthetic */
    char mods[128], tname[512], fname[256];
    uint32_t acc = f->access_flags;
    dcsb init = {0};
    int has_init = 0;
    if (f->has_init_value && (acc & 0x0008)) {
        switch (f->value_type) {
        case VALUE_TYPE_BYTE: case VALUE_TYPE_SHORT: case VALUE_TYPE_CHAR:
        case VALUE_TYPE_INT:
            dcsb_add(&init, " = %d", (int32_t)f->value_int);
            has_init = 1;
            break;
        case VALUE_TYPE_BOOL:
            dcsb_add(&init, " = %s", f->value_int ? "true" : "false");
            has_init = 1;
            break;
        case VALUE_TYPE_LONG:
            dcsb_add(&init, " = 0x%016llxL", (unsigned long long)f->value_int);
            has_init = 1;
            break;
        case VALUE_TYPE_FLOAT: {
            float fv = (float)f->value_double;
            uint32_t bits;
            memcpy(&bits, &fv, 4);
            dcsb_add(&init, " = Float.intBitsToFloat(0x%08x)", bits);
            has_init = 1;
            break;
        }
        case VALUE_TYPE_DOUBLE: {
            double dv = f->value_double;
            uint64_t bits;
            memcpy(&bits, &dv, 8);
            dcsb_add(&init, " = Double.longBitsToDouble(0x%016llxL)",
                     (unsigned long long)bits);
            has_init = 1;
            break;
        }
        case VALUE_TYPE_STRING: {
            char *s = cf_unquote_smali(f->value_str);
            dcsb_add(&init, " = ");
            dc_escape(&init, s ? s : "");
            free(s);
            has_init = 1;
            break;
        }
        default:
            break;
        }
    }
    if (!has_init) acc &= ~0x0010u; /* final without initializer would not compile */
    fmods(acc, is_iface, mods, sizeof(mods));
    dc_jtype(f->type, tname, sizeof(tname));
    dc_ident(f->name, fname, sizeof(fname));
    dcsb_add(src, "    %s%s %s%s;\n", mods, tname, fname, init.buf ? init.buf : "");
    dcsb_free(&init);
    return 1;
}

static void emit_method_body_text(dcsb *src, smali_class_def_t *c, const char *simple,
                                  smali_method_def_t *m, int *n_methods,
                                  int *n_skipped)
{
    dcm x;
    memset(&x, 0, sizeof(x));
    x.m = m;
    x.cls = c;
    x.sig = m->signature ? m->signature : "()V";
    x.regs = m->registers_count;
    if (x.regs == 0) x.regs = m->locals_count + m->ins_count;
    x.ins_count = m->ins_count;
    x.is_static = (m->access_flags & 0x0008) != 0;
    x.is_ctor = m->name && strcmp(m->name, "<init>") == 0;
    x.is_clinit = m->name && strcmp(m->name, "<clinit>") == 0;
    x.n_ins = m->insns_count;
    int unsupported = 0;
    dc_method_emit(&x, src, simple, &unsupported);
    if (unsupported) (*n_skipped)++;
    (*n_methods)++;
    dc_free_dcm(&x);
}

char *dc_class_source(smali_class_def_t *c, int *n_methods, int *n_skipped,
                      char *why, size_t whycap)
{
    if (n_methods) *n_methods = 0;
    if (n_skipped) *n_skipped = 0;
    if (!c || !c->descriptor) return NULL;
    (void)why;
    (void)whycap;
    const char *d = c->descriptor;
    size_t dl = strlen(d);
    if (dl < 3 || d[0] != 'L' || d[dl - 1] != ';') return NULL;
    char internal[512];
    size_t il = dl - 2;
    if (il >= sizeof(internal)) il = sizeof(internal) - 1;
    memcpy(internal, d + 1, il);
    internal[il] = '\0';
    char simple[256], pkg[512];
    int is_iface = (c->access_flags & 0x0200) != 0;
    int is_enum = dc_is_enum(c);
    dc_split_class(internal, simple, sizeof(simple), pkg, sizeof(pkg));
    dcsb src = {0};
    dc_emit_head(&src, c, simple, pkg, is_iface, is_enum);
    if (is_enum) dc_enum_constants(c, &src);
    int nf = 0;
    for (uint32_t i = 0; i < c->static_field_count; i++) {
        const smali_field_def_t *f = &c->static_fields[i];
        if (is_enum && (dc_enum_is_const(f) || (f->name && strcmp(f->name, "$VALUES") == 0)))
            continue;
        nf += emit_field(&src, f, is_iface);
    }
    for (uint32_t i = 0; i < c->instance_field_count; i++)
        nf += emit_field(&src, &c->instance_fields[i], 0);
    if (nf) dcsb_add(&src, "\n");
    int nm = 0, ns = 0;
    /* static initializer */
    dcsb cl = {0};
    for (uint32_t i = 0; !is_enum && i < c->direct_method_count; i++) {
        smali_method_def_t *m = &c->direct_methods[i];
        if (!m->name || strcmp(m->name, "<clinit>") != 0) continue;
        int before = ns;
        emit_method_body_text(&cl, c, simple, m, &nm, &ns);
        if (ns > before) dcsb_free(&cl);
    }
    if (cl.len) {
        dcsb_add(&src, "    static {\n        __ejClinit();\n    }\n\n");
        dcsb_add(&src, "%s", cl.buf);
        dcsb_add(&src, "\n");
    }
    dcsb_free(&cl);
    for (int pass = 0; pass < 2; pass++) {
        smali_method_def_t *list = pass == 0 ? c->direct_methods : c->virtual_methods;
        uint32_t count = pass == 0 ? c->direct_method_count : c->virtual_method_count;
        for (uint32_t i = 0; i < count; i++) {
            smali_method_def_t *m = &list[i];
            if (m->name && strcmp(m->name, "<clinit>") == 0) continue;
            if (is_enum && dc_enum_skip_method(m)) continue;
            emit_method_body_text(&src, c, simple, m, &nm, &ns);
            dcsb_add(&src, "\n");
        }
    }
    if (!is_iface)
        dcsb_add(&src, "    @SuppressWarnings(\"unchecked\")\n"
                       "    private static <T extends Throwable> void __ejThrow(Throwable t) throws T {\n"
                       "        throw (T) t;\n    }\n");
    dcsb_add(&src, "}\n");
    if (n_methods) *n_methods = nm;
    if (n_skipped) *n_skipped = ns;
    char *out = src.buf;
    if (!out) out = strdup("");
    return out;
}

int dc_write_class_file(const char *out_dir, const char *relpath,
                        const char *source, size_t len)
{
    char path[2048];
    snprintf(path, sizeof(path), "%s/%s", out_dir, relpath);
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        mkdir(path, 0755);
        *p = '/';
    }
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    size_t w = fwrite(source, 1, len, fp);
    fclose(fp);
    return w == len ? 0 : -1;
}
