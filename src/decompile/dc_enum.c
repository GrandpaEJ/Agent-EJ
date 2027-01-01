#include "dc_internal.h"
#include <stdio.h>
#include <string.h>

int dc_is_enum(const smali_class_def_t *c)
{
    return c && c->super_class && strcmp(c->super_class, "Ljava/lang/Enum;") == 0;
}

int dc_enum_is_const(const smali_field_def_t *f)
{
    return f && (f->access_flags & 0x4000) != 0;
}

int dc_enum_skip_method(const smali_method_def_t *m)
{
    if (!m) return 0;
    const char *n = m->name ? m->name : "";
    if (strcmp(n, "<init>") == 0 || strcmp(n, "<clinit>") == 0) return 1;
    if (strcmp(n, "$values") == 0) return 1;
    if ((m->access_flags & 0x0008) &&
        (strcmp(n, "values") == 0 || strcmp(n, "valueOf") == 0)) return 1;
    if (m->access_flags & 0x1000) return 1; /* synthetic */
    return 0;
}

static int const_named(const smali_class_def_t *c, const char *name)
{
    for (uint32_t i = 0; i < c->static_field_count; i++) {
        const smali_field_def_t *f = &c->static_fields[i];
        if ((f->access_flags & 0x4000) && f->name && strcmp(f->name, name) == 0)
            return 1;
    }
    return 0;
}

static void add_const(dcsb *out, const char *name, int *first)
{
    char id[256];
    dc_ident(name, id, sizeof(id));
    dcsb_add(out, "%s%s", *first ? "    " : ", ", id);
    *first = 0;
}

/* Declaration order is recovered from the compiler-generated <clinit>: it
 * stores each constant with sput-object in declaration order. */
void dc_enum_constants(const smali_class_def_t *c, dcsb *out)
{
    const smali_method_def_t *cl = NULL;
    for (uint32_t i = 0; i < c->direct_method_count; i++) {
        if (c->direct_methods[i].name &&
            strcmp(c->direct_methods[i].name, "<clinit>") == 0) {
            cl = &c->direct_methods[i];
            break;
        }
    }
    int first = 1;
    if (cl) {
        for (uint32_t i = 0; i < cl->insns_count; i++) {
            const smali_insn_t *ins = &cl->insns[i];
            if (ins->op != 0x69 || !ins->ref_str) continue; /* sput-object */
            const char *arrow = strstr(ins->ref_str, "->");
            if (!arrow) continue;
            const char *p = arrow + 2;
            const char *colon = strchr(p, ':');
            size_t n = colon ? (size_t)(colon - p) : strlen(p);
            char name[256];
            if (n == 0 || n >= sizeof(name)) continue;
            memcpy(name, p, n);
            name[n] = '\0';
            if (!const_named(c, name)) continue;
            add_const(out, name, &first);
        }
    }
    if (first) {
        for (uint32_t i = 0; i < c->static_field_count; i++) {
            const smali_field_def_t *f = &c->static_fields[i];
            if (!(f->access_flags & 0x4000) || !f->name) continue;
            add_const(out, f->name, &first);
        }
    }
    if (!first) dcsb_add(out, ";\n");
    else dcsb_add(out, "    ;\n");
}
