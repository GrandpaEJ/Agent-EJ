/* DEX statistics and the shared analysis helpers (string builder, signature
 * construction, bounds-checked code_item access).  See dex_analysis.h. */
#define DEX_ANALYSIS_INTERNAL
#include "format_dex_internal.h"
#include "dex_analysis.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int dexan_uleb(const uint8_t **pp, const uint8_t *end, uint32_t *v) {
    const uint8_t *p = *pp;
    uint32_t out = 0;
    for (int i = 0; i < 5; i++) {
        if (p >= end) return 0;
        uint8_t b = *p++;
        if (i == 4 && (b & 0xf0)) return 0;
        out |= (uint32_t)(b & 0x7f) << (7 * i);
        if (!(b & 0x80)) { *pp = p; *v = out; return 1; }
    }
    return 0;
}

/* ---- growable string builder ------------------------------------------- */

void dexan_buf_init(dexan_buf *b) { b->p = NULL; b->len = 0; b->cap = 0; b->oom = 0; }

static int buf_need(dexan_buf *b, size_t need) {
    if (b->oom) return 0;
    if (need <= b->cap) return 1;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) { b->oom = 1; return 0; }
        cap *= 2;
    }
    char *p = realloc(b->p, cap);
    if (!p) { b->oom = 1; return 0; }
    b->p = p; b->cap = cap;
    return 1;
}

void dexan_buf_add(dexan_buf *b, const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    if (n > SIZE_MAX - b->len - 1 || !buf_need(b, b->len + n + 1)) {
        b->oom = 1; return;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

void dexan_buf_addf(dexan_buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0 || !buf_need(b, b->len + (size_t)need + 1)) {
        b->oom = 1; return;
    }
    va_start(ap, fmt);
    vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap);
    va_end(ap);
    b->len += (size_t)need;
}

void dexan_buf_json(dexan_buf *b, const char *s) {
    dexan_buf_add(b, "\"");
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        switch (*p) {
        case '"':  dexan_buf_add(b, "\\\""); break;
        case '\\': dexan_buf_add(b, "\\\\"); break;
        case '\b': dexan_buf_add(b, "\\b"); break;
        case '\f': dexan_buf_add(b, "\\f"); break;
        case '\n': dexan_buf_add(b, "\\n"); break;
        case '\r': dexan_buf_add(b, "\\r"); break;
        case '\t': dexan_buf_add(b, "\\t"); break;
        default:
            if (*p < 0x20 || *p >= 0x7f) dexan_buf_addf(b, "\\u%04x", *p);
            else {
                char c[2] = { (char)*p, '\0' };
                dexan_buf_add(b, c);
            }
        }
    }
    dexan_buf_add(b, "\"");
}

char *dexan_buf_take(dexan_buf *b) {
    if (b->oom) {
        free(b->p);
        b->p = NULL; b->len = b->cap = 0;
        return NULL;
    }
    if (!b->p) return strdup("");
    char *p = b->p;
    b->p = NULL; b->len = b->cap = 0;
    return p;
}

/* ---- table views -------------------------------------------------------- */

const char *dexan_type_desc(dex_ctx *c, uint32_t type_idx) {
    if (!c || type_idx >= c->type_count || !c->type_ids) return "";
    int si = c->type_ids[type_idx];
    if (si < 0 || (uint32_t)si >= c->string_count ||
        (uint32_t)si >= (uint32_t)c->sp.count || !c->sp.strings[si]) return "";
    return c->sp.strings[si];
}

static const char *pool_str(dex_ctx *c, uint32_t idx) {
    if (!c || idx >= c->string_count || idx >= (uint32_t)c->sp.count ||
        !c->sp.strings[idx]) return "";
    return c->sp.strings[idx];
}

char *dexan_method_sig(dex_ctx *c, uint32_t method_idx) {
    if (!c || method_idx >= c->method_count || !c->methods) return NULL;
    const dex_method_id *m = &c->methods[method_idx];
    if (m->class_idx >= c->type_count || m->proto_idx >= c->proto_count ||
        m->name_idx >= c->string_count) return NULL;
    const char *cls = dexan_type_desc(c, m->class_idx);
    const char *name = pool_str(c, m->name_idx);
    if (!cls[0] || !name[0]) return NULL;
    const dex_proto *pr = &c->protos[m->proto_idx];
    if (pr->return_type_idx >= c->type_count) return NULL;

    dexan_buf b;
    dexan_buf_init(&b);
    dexan_buf_addf(&b, "%s->%s(", cls, name);
    uint32_t po = pr->params_off;
    if (po) {
        if ((size_t)po + 4 > c->size) { free(b.p); return NULL; }
        uint32_t n = dexan_rd32(c->data + po);
        if ((size_t)po + 4 + (size_t)n * 2 > c->size) { free(b.p); return NULL; }
        for (uint32_t i = 0; i < n; i++) {
            uint32_t ti = dexan_rd16(c->data + po + 4 + i * 2);
            if (ti >= c->type_count) { free(b.p); return NULL; }
            dexan_buf_add(&b, dexan_type_desc(c, ti));
        }
    }
    dexan_buf_addf(&b, ")%s", dexan_type_desc(c, pr->return_type_idx));
    return dexan_buf_take(&b);
}

char *dexan_field_sig(dex_ctx *c, uint32_t field_idx) {
    if (!c || field_idx >= c->field_count || !c->fields) return NULL;
    const dex_field *f = &c->fields[field_idx];
    if (f->class_idx >= c->type_count || f->type_idx >= c->type_count ||
        f->name_idx >= c->string_count) return NULL;
    const char *cls = dexan_type_desc(c, f->class_idx);
    const char *name = pool_str(c, f->name_idx);
    if (!cls[0] || !name[0]) return NULL;
    dexan_buf b;
    dexan_buf_init(&b);
    dexan_buf_addf(&b, "%s->%s:%s", cls, name, dexan_type_desc(c, f->type_idx));
    return dexan_buf_take(&b);
}

int dexan_code_read(dex_ctx *c, uint32_t code_off, dexan_code *out) {
    if (!c || !out || !code_off || (size_t)code_off > c->size ||
        c->size - code_off < 16) return 0;
    const uint8_t *p = c->data + code_off;
    size_t rem = c->size - code_off;
    uint32_t tries = dexan_rd16(p + 6);
    uint32_t n = dexan_rd32(p + 12);
    if (n > (rem - 16) / 2) return 0;
    size_t off = 16 + (size_t)n * 2;
    if (tries) {
        if (n & 1) off += 2;
        if (off > rem || (size_t)tries * 8 > rem - off) return 0;
        out->tries = p + off;
        off += (size_t)tries * 8;
        if (off >= rem) return 0;
        out->handlers = p + off;
    } else {
        out->tries = p + off;
        out->handlers = p + off;
    }
    out->insns = p + 16;
    out->insns_size = n;
    out->tries_size = tries;
    return 1;
}

/* ---- stats -------------------------------------------------------------- */

static int count_handlers(const uint8_t *p, const uint8_t *end, uint32_t *out) {
    return p && dexan_uleb(&p, end, out);
}

typedef struct { dex_stats_t *s; } stat_refs;

static int count_ref(void *u, int kind, uint32_t idx) {
    stat_refs *r = (stat_refs *)u;
    (void)idx;
    switch (kind) {
    case DEXAN_REF_METHOD: r->s->refs_method++; break;
    case DEXAN_REF_FIELD:  r->s->refs_field++;  break;
    case DEXAN_REF_TYPE:   r->s->refs_type++;   break;
    case DEXAN_REF_STRING: r->s->refs_string++; break;
    }
    return 0;
}

int dex_stats(const uint8_t *data, size_t size, dex_stats_t *out) {
    if (!data || !out) return -1;
    memset(out, 0, sizeof(*out));
    if (!dexan_validate(data, size)) return -1;
    dex_ctx *c = dex_parse(data, size);
    if (!c) return -1;

    out->classes = c->class_count;
    out->methods = c->method_count;
    out->fields = c->field_count;
    out->strings = c->string_count;
    out->types = c->type_count;
    out->protos = c->proto_count;

    for (uint32_t i = 0; i < c->class_count; i++) {
        dex_class *k = &c->classes[i];
        uint32_t nm = (uint32_t)k->direct_count + (uint32_t)k->virtual_count;
        if (nm > out->largest_class_methods) {
            out->largest_class_methods = nm;
            snprintf(out->largest_class, sizeof(out->largest_class), "%s",
                     dexan_type_desc(c, k->class_idx));
        }
        for (int pass = 0; pass < 2; pass++) {
            int n = pass ? k->virtual_count : k->direct_count;
            dex_method_enc *me = pass ? k->virtual : k->direct;
            for (int j = 0; j < n; j++) {
                if (me[j].access_flags & 0x0100u) out->native_methods++;
                if (me[j].access_flags & 0x0400u) out->abstract_methods++;
                if (me[j].access_flags & 0x0020u) out->synchronized_methods++;
                dexan_code ci;
                if (!me[j].code_off || !dexan_code_read(c, me[j].code_off, &ci))
                    continue;
                out->code_items++;
                out->instructions += ci.insns_size;
                out->try_blocks += ci.tries_size;
                if (ci.tries_size) {
                    uint32_t nh;
                    if (count_handlers(ci.handlers, c->data + c->size, &nh))
                        out->catch_handlers += nh;
                }
                stat_refs sr = { out };
                dexan_scan_refs(c, &ci, count_ref, &sr);
            }
        }
    }
    dex_free(c);
    return 0;
}

char *dex_stats_json(const uint8_t *data, size_t size) {
    dex_stats_t s;
    if (dex_stats(data, size, &s)) return NULL;
    dexan_buf b;
    dexan_buf_init(&b);
    dexan_buf_addf(&b,
        "{\"classes\":%u,\"methods\":%u,\"fields\":%u,\"strings\":%u,"
        "\"types\":%u,\"protos\":%u,\"code_items\":%u,\"instructions\":%u,"
        "\"try_blocks\":%u,\"catch_handlers\":%u,"
        "\"refs_method\":%u,\"refs_field\":%u,\"refs_type\":%u,"
        "\"refs_string\":%u,\"native_methods\":%u,\"abstract_methods\":%u,"
        "\"synchronized_methods\":%u,\"largest_class_methods\":%u,"
        "\"largest_class\":",
        s.classes, s.methods, s.fields, s.strings, s.types, s.protos,
        s.code_items, s.instructions, s.try_blocks, s.catch_handlers,
        s.refs_method, s.refs_field, s.refs_type, s.refs_string,
        s.native_methods, s.abstract_methods, s.synchronized_methods,
        s.largest_class_methods);
    dexan_buf_json(&b, s.largest_class);
    dexan_buf_add(&b, "}");
    return dexan_buf_take(&b);
}
