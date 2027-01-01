#include "jcf_read.h"
#include "jcf_rd.h"
#include <stdlib.h>
#include <string.h>

int jcf_parse_fields(jcf_rd *r, jcf_class *c)
{
    uint16_t n = jcf_r2(r);
    if (r->bad || n > 8192) return -1;
    c->fields = calloc(n ? n : 1, sizeof(jcf_field));
    if (!c->fields) return -1;
    for (uint16_t i = 0; i < n; i++) {
        jcf_field *f = &c->fields[c->n_fields];
        f->access = jcf_r2(r);
        f->name = jcf_utf8_dup(c, jcf_r2(r));
        f->desc = jcf_utf8_dup(c, jcf_r2(r));
        uint16_t ac = jcf_r2(r);
        for (uint16_t a = 0; a < ac; a++) {
            uint16_t an = jcf_r2(r);
            uint32_t alen = jcf_r4(r);
            if (r->pos + alen > r->n) return -1;
            const char *nm = jcf_cp_utf8(c, an);
            if (nm && strcmp(nm, "ConstantValue") == 0 && alen == 2) {
                uint16_t ci = (uint16_t)((r->p[r->pos] << 8) | r->p[r->pos + 1]);
                if (ci && ci < c->cp_count) {
                    jcf_cp *ce = &c->cp[ci];
                    f->has_const = 1;
                    f->const_tag = ce->tag;
                    f->const_bits = ce->bits;
                    f->const_wide = ce->wide;
                    if (ce->tag == 8) f->const_str = jcf_utf8_dup(c, ce->a);
                    if (ce->tag == 7) f->const_str = jcf_utf8_dup(c, ce->a);
                }
            }
            r->pos += alen;
        }
        if (r->bad) return -1;
        c->n_fields++;
    }
    return 0;
}

static int parse_code_attr(jcf_rd *r, jcf_class *c, jcf_method *m)
{
    uint32_t alen = jcf_r4(r);
    size_t end = r->pos + alen;
    if (end > r->n) return -1;
    m->max_stack = jcf_r2(r);
    m->max_locals = jcf_r2(r);
    m->code_len = jcf_r4(r);
    if (r->pos + m->code_len > end) return -1;
    m->code = malloc(m->code_len ? m->code_len : 1);
    if (!m->code) return -1;
    memcpy(m->code, r->p + r->pos, m->code_len);
    r->pos += m->code_len;
    uint16_t ne = jcf_r2(r);
    m->excs = calloc(ne ? ne : 1, sizeof(jcf_exc));
    for (uint16_t i = 0; i < ne; i++) {
        m->excs[i].start = jcf_r2(r);
        m->excs[i].end = jcf_r2(r);
        m->excs[i].handler = jcf_r2(r);
        uint16_t ct = jcf_r2(r);
        m->excs[i].catch_type = ct;
    }
    m->n_exc = ne;
    r->pos = end;
    (void)c;
    return r->bad ? -1 : 0;
}

int jcf_parse_methods(jcf_rd *r, jcf_class *c)
{
    uint16_t n = jcf_r2(r);
    if (r->bad || n > 8192) return -1;
    c->methods = calloc(n ? n : 1, sizeof(jcf_method));
    if (!c->methods) return -1;
    for (uint16_t i = 0; i < n; i++) {
        jcf_method *m = &c->methods[c->n_methods];
        m->access = jcf_r2(r);
        m->name = jcf_utf8_dup(c, jcf_r2(r));
        m->desc = jcf_utf8_dup(c, jcf_r2(r));
        uint16_t ac = jcf_r2(r);
        for (uint16_t a = 0; a < ac; a++) {
            uint16_t an = jcf_r2(r);
            const char *nm = jcf_cp_utf8(c, an);
            if (nm && strcmp(nm, "Code") == 0) {
                if (parse_code_attr(r, c, m) != 0) return -1;
                m->has_code = 1;
            } else {
                uint32_t alen = jcf_r4(r);
                if (r->pos + alen > r->n) return -1;
                r->pos += alen;
            }
        }
        if (r->bad) return -1;
        c->n_methods++;
    }
    return 0;
}


static int parse_boot(jcf_rd *r, jcf_class *c, uint32_t alen)
{
    size_t end = r->pos + alen;
    if (end > r->n) return -1;
    uint16_t n = jcf_r2(r);
    if (n > 4096) return -1;
    c->boots = calloc(n ? n : 1, sizeof(jcf_boot));
    if (!c->boots) return -1;
    for (uint16_t i = 0; i < n; i++) {
        jcf_boot *b = &c->boots[c->n_boots];
        b->method_ref = jcf_r2(r);
        uint16_t na = jcf_r2(r);
        if (na > 256) return -1;
        b->n_args = na;
        b->args = calloc(na ? na : 1, sizeof(uint16_t));
        if (!b->args) return -1;
        for (uint16_t a = 0; a < na; a++) b->args[a] = jcf_r2(r);
        if (r->bad) return -1;
        c->n_boots++;
    }
    r->pos = end;
    return 0;
}

int jcf_parse_attrs(jcf_rd *r, jcf_class *c)
{
    uint16_t ac = jcf_r2(r);
    for (uint16_t a = 0; a < ac; a++) {
        uint16_t an = jcf_r2(r);
        uint32_t alen = jcf_r4(r);
        if (r->pos + alen > r->n) return -1;
        const char *nm = jcf_cp_utf8(c, an);
        if (nm && strcmp(nm, "SourceFile") == 0 && alen == 2) {
            uint16_t si = (uint16_t)((r->p[r->pos] << 8) | r->p[r->pos + 1]);
            c->source = jcf_utf8_dup(c, si);
            r->pos += alen;
        } else if (nm && strcmp(nm, "BootstrapMethods") == 0) {
            if (parse_boot(r, c, alen) != 0) return -1;
        } else {
            r->pos += alen;
        }
    }
    return r->bad ? -1 : 0;
}

