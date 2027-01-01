#include "cf_cp.h"
#include <stdlib.h>
#include <string.h>

void cf_cp_init(cf_cp *cp)
{
    memset(cp, 0, sizeof(*cp));
    cp->count = 1; /* slot 0 is never referenced */
}

void cf_cp_free(cf_cp *cp)
{
    if (!cp) return;
    for (uint16_t i = 1; i < cp->count; i++) free(cp->e[i].utf);
    free(cp->e);
    memset(cp, 0, sizeof(*cp));
}

/* Encode a UTF-8 C string as JVM modified UTF-8 (NUL -> C0 80, supplementary
 * code points as CESU-8 surrogate pairs). */
static int mutf8_put(cf_buf *b, const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t c = *p;
        if (c >= 0xF0 && p[1] && p[2] && p[3]) {
            c = ((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) |
                ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            p += 4;
        } else if (c >= 0xE0 && p[1] && p[2]) {
            c = ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            p += 3;
        } else if (c >= 0xC0 && p[1]) {
            c = ((c & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else {
            p += 1;
        }
        if (c == 0) {
            if (cf_buf_u2(b, 0xC080) != 0) return -1;
        } else if (c <= 0x7F) {
            if (cf_buf_u1(b, (uint8_t)c) != 0) return -1;
        } else if (c <= 0x7FF) {
            if (cf_buf_u1(b, (uint8_t)(0xC0 | (c >> 6))) != 0) return -1;
            if (cf_buf_u1(b, (uint8_t)(0x80 | (c & 0x3F))) != 0) return -1;
        } else if (c <= 0xFFFF) {
            if (cf_buf_u1(b, (uint8_t)(0xE0 | (c >> 12))) != 0) return -1;
            if (cf_buf_u1(b, (uint8_t)(0x80 | ((c >> 6) & 0x3F))) != 0) return -1;
            if (cf_buf_u1(b, (uint8_t)(0x80 | (c & 0x3F))) != 0) return -1;
        } else {
            uint32_t v = c - 0x10000;
            uint32_t hi = 0xD800 | (v >> 10), lo = 0xDC00 | (v & 0x3FF);
            uint32_t pair[2] = { hi, lo };
            for (int k = 0; k < 2; k++) {
                uint32_t u = pair[k];
                if (cf_buf_u1(b, (uint8_t)(0xE0 | (u >> 12))) != 0) return -1;
                if (cf_buf_u1(b, (uint8_t)(0x80 | ((u >> 6) & 0x3F))) != 0) return -1;
                if (cf_buf_u1(b, (uint8_t)(0x80 | (u & 0x3F))) != 0) return -1;
            }
        }
    }
    return 0;
}

static uint16_t cp_alloc(cf_cp *cp, uint16_t slots)
{
    if (cp->count + slots > 0xFFFF) return 0;
    if (cp->count + slots > cp->cap) {
        uint16_t cap = cp->cap ? cp->cap : 64;
        while (cap < cp->count + slots) cap = (uint16_t)(cap * 2);
        cf_cp_entry *e = realloc(cp->e, (size_t)cap * sizeof(*e));
        if (!e) return 0;
        cp->e = e;
        cp->cap = cap;
    }
    uint16_t idx = cp->count;
    memset(&cp->e[idx], 0, (size_t)slots * sizeof(*cp->e));
    cp->count = (uint16_t)(cp->count + slots);
    return idx;
}

uint16_t cf_cp_utf8(cf_cp *cp, const char *s)
{
    if (!s) s = "";
    cf_buf b;
    memset(&b, 0, sizeof(b));
    if (mutf8_put(&b, s) != 0) { cf_buf_free(&b); return 0; }
    for (uint16_t i = 1; i < cp->count; i++) {
        cf_cp_entry *e = &cp->e[i];
        if (e->tag != CF_TAG_UTF8) continue;
        if (e->utf_len == b.len && memcmp(e->utf, b.data, b.len) == 0) {
            cf_buf_free(&b);
            return i;
        }
    }
    uint16_t idx = cp_alloc(cp, 1);
    if (!idx) { cf_buf_free(&b); return 0; }
    cp->e[idx].tag = CF_TAG_UTF8;
    cp->e[idx].utf = (char *)b.data;
    cp->e[idx].utf_len = (uint32_t)b.len;
    return idx;
}

static uint16_t cp_pair(cf_cp *cp, uint8_t tag, uint16_t a, uint16_t b)
{
    for (uint16_t i = 1; i < cp->count; i++) {
        cf_cp_entry *e = &cp->e[i];
        if (e->tag == tag && e->a == a && e->b == b) return i;
    }
    uint16_t idx = cp_alloc(cp, 1);
    if (!idx) return 0;
    cp->e[idx].tag = tag;
    cp->e[idx].a = a;
    cp->e[idx].b = b;
    return idx;
}

uint16_t cf_cp_class(cf_cp *cp, const char *internal_name)
{
    uint16_t u = cf_cp_utf8(cp, internal_name);
    return u ? cp_pair(cp, CF_TAG_CLASS, u, 0) : 0;
}

uint16_t cf_cp_string(cf_cp *cp, const char *s)
{
    uint16_t u = cf_cp_utf8(cp, s);
    return u ? cp_pair(cp, CF_TAG_STRING, u, 0) : 0;
}

uint16_t cf_cp_int(cf_cp *cp, int32_t v)
{
    uint32_t bits = (uint32_t)v;
    for (uint16_t i = 1; i < cp->count; i++) {
        cf_cp_entry *e = &cp->e[i];
        if (e->tag == CF_TAG_INT && e->a == bits) return i;
    }
    uint16_t idx = cp_alloc(cp, 1);
    if (!idx) return 0;
    cp->e[idx].tag = CF_TAG_INT;
    cp->e[idx].a = bits;
    return idx;
}

uint16_t cf_cp_float_bits(cf_cp *cp, uint32_t bits)
{
    for (uint16_t i = 1; i < cp->count; i++) {
        cf_cp_entry *e = &cp->e[i];
        if (e->tag == CF_TAG_FLOAT && e->a == bits) return i;
    }
    uint16_t idx = cp_alloc(cp, 1);
    if (!idx) return 0;
    cp->e[idx].tag = CF_TAG_FLOAT;
    cp->e[idx].a = bits;
    return idx;
}

uint16_t cf_cp_long(cf_cp *cp, int64_t v)
{
    uint64_t bits = (uint64_t)v;
    for (uint16_t i = 1; i < cp->count; i++) {
        cf_cp_entry *e = &cp->e[i];
        if (e->tag == CF_TAG_LONG && e->wide == bits) return i;
    }
    uint16_t idx = cp_alloc(cp, 2);
    if (!idx) return 0;
    cp->e[idx].tag = CF_TAG_LONG;
    cp->e[idx].wide = bits;
    return idx;
}

uint16_t cf_cp_double_bits(cf_cp *cp, uint64_t bits)
{
    for (uint16_t i = 1; i < cp->count; i++) {
        cf_cp_entry *e = &cp->e[i];
        if (e->tag == CF_TAG_DOUBLE && e->wide == bits) return i;
    }
    uint16_t idx = cp_alloc(cp, 2);
    if (!idx) return 0;
    cp->e[idx].tag = CF_TAG_DOUBLE;
    cp->e[idx].wide = bits;
    return idx;
}

uint16_t cf_cp_nat(cf_cp *cp, const char *name, const char *desc)
{
    uint16_t n = cf_cp_utf8(cp, name), d = cf_cp_utf8(cp, desc);
    return (n && d) ? cp_pair(cp, CF_TAG_NAMEANDTYPE, n, d) : 0;
}

uint16_t cf_cp_fieldref(cf_cp *cp, const char *cls, const char *name,
                        const char *desc, int is_iface)
{
    uint16_t c = cf_cp_class(cp, cls), nt = cf_cp_nat(cp, name, desc);
    if (!c || !nt) return 0;
    return cp_pair(cp, is_iface ? CF_TAG_IFMETHODREF : CF_TAG_FIELDREF, c, nt);
}

uint16_t cf_cp_methodref(cf_cp *cp, const char *cls, const char *name,
                         const char *desc, int is_iface)
{
    uint16_t c = cf_cp_class(cp, cls), nt = cf_cp_nat(cp, name, desc);
    if (!c || !nt) return 0;
    return cp_pair(cp, is_iface ? CF_TAG_IFMETHODREF : CF_TAG_METHODREF, c, nt);
}

int cf_cp_write(const cf_cp *cp, cf_buf *out)
{
    if (cf_buf_u2(out, cp->count) != 0) return -1;
    for (uint16_t i = 1; i < cp->count; i++) {
        const cf_cp_entry *e = &cp->e[i];
        if (e->tag == 0) continue; /* second slot of a long/double */
        if (cf_buf_u1(out, e->tag) != 0) return -1;
        switch (e->tag) {
        case CF_TAG_UTF8:
            if (cf_buf_u2(out, (uint16_t)e->utf_len) != 0) return -1;
            if (cf_buf_bytes(out, e->utf, e->utf_len) != 0) return -1;
            break;
        case CF_TAG_CLASS: case CF_TAG_STRING:
            if (cf_buf_u2(out, (uint16_t)e->a) != 0) return -1;
            break;
        case CF_TAG_INT: case CF_TAG_FLOAT:
            if (cf_buf_u4(out, e->a) != 0) return -1;
            break;
        case CF_TAG_LONG: case CF_TAG_DOUBLE:
            if (cf_buf_u8(out, e->wide) != 0) return -1;
            break;
        default: /* Fieldref/Methodref/InterfaceMethodref/NameAndType */
            if (cf_buf_u2(out, (uint16_t)e->a) != 0) return -1;
            if (cf_buf_u2(out, (uint16_t)e->b) != 0) return -1;
            break;
        }
    }
    return 0;
}
