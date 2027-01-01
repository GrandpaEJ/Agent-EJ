#include "jvm_emit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void jcf_access_tokens(uint16_t access, const char *name, int is_method, jsb *b)
{
    const char *toks[16];
    int n = 0;
    if (access & 0x0001) toks[n++] = "public";
    if (access & 0x0002) toks[n++] = "private";
    if (access & 0x0004) toks[n++] = "protected";
    if (access & 0x0008) toks[n++] = "static";
    if (access & 0x0010) toks[n++] = "final";
    if (is_method) {
        if (access & 0x0020) toks[n++] = "synchronized";
        if (access & 0x0040) toks[n++] = "bridge";
        if (access & 0x0080) toks[n++] = "varargs";
        if (access & 0x0100) toks[n++] = "native";
        if (access & 0x0400) toks[n++] = "abstract";
        if (access & 0x0800) toks[n++] = "strictfp";
    } else {
        if (access & 0x0040) toks[n++] = "volatile";
        if (access & 0x0080) toks[n++] = "transient";
        if (access & 0x0200) toks[n++] = "interface";
        if (access & 0x2000) toks[n++] = "annotation";
        if (access & 0x4000) toks[n++] = "enum";
    }
    if (access & 0x1000) toks[n++] = "synthetic";
    if (is_method && name && strcmp(name, "<init>") == 0) toks[n++] = "constructor";
    for (int i = 0; i < n; i++) jsb_addf(b, "%s ", toks[i]);
}

static void quote_smali(jsb *b, const char *s)
{
    jsb_addf(b, "\"");
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        if (*p == '"' || *p == '\\') jsb_addf(b, "\\%c", *p);
        else if (*p == '\n') jsb_addf(b, "\\n");
        else if (*p == '\t') jsb_addf(b, "\\t");
        else if (*p == '\r') jsb_addf(b, "\\r");
        else jsb_addf(b, "%c", *p);
    }
    jsb_addf(b, "\"");
}

static void field_const_value(const jcf_field *f, jsb *b)
{
    if (!f->has_const || !(f->access & 0x0008)) return;
    char d = f->desc && f->desc[0] ? f->desc[0] : 'I';
    if (f->const_tag == 3) {
        jsb_addf(b, " = 0x%x", f->const_bits);
        (void)d;
    } else if (f->const_tag == 5) {
        jsb_addf(b, " = 0x%llxL", (unsigned long long)f->const_wide);
    } else if (f->const_tag == 4) {
        float v;
        uint32_t bits = f->const_bits;
        memcpy(&v, &bits, 4);
        jsb_addf(b, " = %.9gf", (double)v);
    } else if (f->const_tag == 6) {
        double v;
        uint64_t bits = f->const_wide;
        memcpy(&v, &bits, 8);
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "%.17g", v);
        if (!strpbrk(tmp, ".eE")) strncat(tmp, ".0", sizeof(tmp) - strlen(tmp) - 1);
        jsb_addf(b, " = %s", tmp);
    } else if (f->const_tag == 8 && f->const_str) {
        jsb_addf(b, " = ");
        quote_smali(b, f->const_str);
    }
}

extern char cf_err_buf[256];
int jcf_to_smali(const jcf_class *c, void *sb)
{
    jsb *b = (jsb *)sb;
    if (!c || !b || !c->this_name) return -1;
    jsb_addf(b, ".class ");
    jcf_access_tokens(c->access, NULL, 0, b);
    jsb_addf(b, "L%s;\n", c->this_name);
    if (c->super_name) jsb_addf(b, ".super L%s;\n", c->super_name);
    if (c->source) {
        jsb_addf(b, ".source ");
        quote_smali(b, c->source);
        jsb_addf(b, "\n");
    }
    for (int i = 0; i < c->n_ifaces; i++)
        jsb_addf(b, ".implements L%s;\n", c->ifaces[i]);
    jsb_addf(b, "\n");
    for (int i = 0; i < c->n_fields; i++) {
        const jcf_field *f = &c->fields[i];
        jsb_addf(b, ".field ");
        jcf_access_tokens(f->access, NULL, 0, b);
        jsb_addf(b, "%s:%s", f->name, f->desc);
        field_const_value(f, b);
        jsb_addf(b, "\n");
    }
    if (c->n_fields) jsb_addf(b, "\n");
    for (int i = 0; i < c->n_methods; i++) {
        if (jvm_method_to_smali(c, &c->methods[i], b) != 0) return -1;
        jsb_addf(b, "\n");
    }
    return 0;
}

int jvm_class_from_bytes(const uint8_t *data, size_t size, void *sb)
{
    jcf_class c;
    if (jcf_parse(data, size, &c) != 0) {
        snprintf(cf_err_buf, 256, "jcf_parse failed");
        return -1;
    }
    int rc = jcf_to_smali(&c, sb);
    jcf_free(&c);
    return rc;
}
