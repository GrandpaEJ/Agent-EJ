#include "jcf_read.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static char *mutf8_decode(const uint8_t *s, size_t len)
{
    char *out = malloc(len * 3 + 4);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < len;) {
        uint8_t c = s[i];
        if (c < 0x80) { out[j++] = (char)c; i++; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < len) {
            out[j++] = (char)(((c & 0x1F) << 6) | (s[i + 1] & 0x3F));
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < len) {
            uint32_t u = ((uint32_t)(c & 0x0F) << 12) |
                         ((uint32_t)(s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
            i += 3;
            if (u >= 0xD800 && u <= 0xDBFF && i + 2 < len && (s[i] & 0xF0) == 0xE0) {
                uint32_t lo = ((uint32_t)(s[i] & 0x0F) << 12) |
                              ((uint32_t)(s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    i += 3;
                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    out[j++] = (char)(0xF0 | (u >> 18));
                    out[j++] = (char)(0x80 | ((u >> 12) & 0x3F));
                    out[j++] = (char)(0x80 | ((u >> 6) & 0x3F));
                    out[j++] = (char)(0x80 | (u & 0x3F));
                    continue;
                }
            }
            out[j++] = (char)(u & 0xFF);
        } else { i++; }
    }
    out[j] = '\0';
    return out;
}

static int parse_cp(jcf_rd *r, jcf_class *c)
{
    uint16_t count = jcf_r2(r);
    if (r->bad || count == 0) return -1;
    c->cp = calloc(count, sizeof(jcf_cp));
    if (!c->cp) return -1;
    c->cp_count = count;
    for (uint16_t i = 1; i < count; i++) {
        uint8_t tag = jcf_r1(r);
        jcf_cp *e = &c->cp[i];
        e->tag = tag;
        switch (tag) {
        case 1: { /* Utf8 */
            uint16_t len = jcf_r2(r);
            if (r->pos + len > r->n) return -1;
            e->utf = mutf8_decode(r->p + r->pos, len);
            r->pos += len;
            break;
        }
        case 3: case 4: e->bits = jcf_r4(r); break;
        case 5: case 6: e->wide = jcf_r8(r); i++; break;
        case 7: case 8: case 16: case 19: case 20: e->a = jcf_r2(r); break;
        case 9: case 10: case 11: case 12: case 17: case 18:
            e->a = jcf_r2(r); e->b = jcf_r2(r); break;
        case 15:
            e->a = jcf_r1(r); e->b = jcf_r2(r); break;
        default: return -1;
        }
        if (r->bad) return -1;
    }
    return 0;
}

static char *class_name_dup(jcf_class *c, uint16_t cp_idx)
{
    const char *n = jcf_cp_class_name(c, cp_idx);
    return strdup(n ? n : "");
}

int jcf_parse(const uint8_t *data, size_t size, jcf_class *out)
{
    memset(out, 0, sizeof(*out));
    jcf_rd r = { data, size, 0, 0 };
    if (size < 10) return -1;
    uint32_t magic = jcf_r4(&r);
    jcf_r2(&r); /* minor */
    jcf_r2(&r); /* major */
    if (magic != 0xCAFEBABEu) return -1;
    if (parse_cp(&r, out) != 0) goto fail;
    out->access = jcf_r2(&r);
    uint16_t this_i = jcf_r2(&r);
    out->this_name = class_name_dup(out, this_i);
    uint16_t sup = jcf_r2(&r);
    out->super_name = sup ? class_name_dup(out, sup) : NULL;
    uint16_t ni = jcf_r2(&r);
    if (ni > 4096) goto fail;
    out->ifaces = calloc(ni ? ni : 1, sizeof(char *));
    for (uint16_t i = 0; i < ni; i++) { uint16_t ci = jcf_r2(&r); out->ifaces[i] = class_name_dup(out, ci); }
    out->n_ifaces = ni;
    if (jcf_parse_fields(&r, out) != 0) goto fail;
    if (jcf_parse_methods(&r, out) != 0) goto fail;
    if (jcf_parse_attrs(&r, out) != 0) goto fail;
    if (r.bad) goto fail;
    return 0;
fail:
    jcf_free(out);
    return -1;
}

void jcf_free(jcf_class *c)
{
    if (!c) return;
    if (c->cp) {
        for (uint16_t i = 1; i < c->cp_count; i++) free(c->cp[i].utf);
        free(c->cp);
    }
    free(c->this_name);
    free(c->super_name);
    for (int i = 0; i < c->n_ifaces; i++) free(c->ifaces ? c->ifaces[i] : NULL);
    free(c->ifaces);
    free(c->source);
    for (int i = 0; i < c->n_fields; i++) {
        free(c->fields[i].name);
        free(c->fields[i].desc);
        free(c->fields[i].const_str);
    }
    free(c->fields);
    for (int i = 0; i < c->n_methods; i++) {
        free(c->methods[i].name);
        free(c->methods[i].desc);
        free(c->methods[i].code);
        free(c->methods[i].excs);
    }
    free(c->methods);
    for (int i = 0; i < c->n_boots; i++) free(c->boots[i].args);
    free(c->boots);
    memset(c, 0, sizeof(*c));
}
