/* DEX cross-references: streaming instruction scan, no prebuilt index.
 * Every query is O(total code units); see dex_analysis.h. */
#define DEX_ANALYSIS_INTERNAL
#include "format_dex_internal.h"
#include "dex_analysis.h"

#include <stdlib.h>
#include <string.h>

/* ---- reference index ---------------------------------------------------- */

int dexan_scan_refs(dex_ctx *c, const dexan_code *ci, dexan_ref_fn fn, void *user) {
    if (!c || !ci || !ci->insns) return 0;
    uint32_t n = ci->insns_size;
    for (uint32_t i = 0; i < n; ) {
        const uint8_t *u = ci->insns + (size_t)i * 2;
        uint8_t op = u[0];
        uint16_t w0 = dexan_rd16(u);
        if (op == 0 && (w0 >> 8) >= 1 && (w0 >> 8) <= 3) {
            uint32_t hb = w0 >> 8;
            uint64_t skip;
            if (i + 2 > n) break;
            if (hb == 1) skip = 4 + (uint64_t)dexan_rd16(u + 2) * 2;
            else if (hb == 2) skip = 2 + (uint64_t)dexan_rd16(u + 2) * 4;
            else {
                if (i + 4 > n) break;
                uint64_t cnt = (uint64_t)dexan_rd16(u + 4) |
                               ((uint64_t)dexan_rd16(u + 6) << 16);
                skip = 4 + ((uint64_t)dexan_rd16(u + 2) * cnt + 1) / 2;
            }
            if (skip > (uint64_t)(n - i)) break;
            i += (uint32_t)skip;
            continue;
        }
        uint32_t w = dexan_width_of(op);
        if (w > n - i) break;
        int kind = dexan_ref_kind(op);
        if (kind && w >= 2) {
            uint32_t idx = dexan_rd16(u + 2);
            if (op == 0x1b) idx |= (uint32_t)dexan_rd16(u + 4) << 16;
            uint32_t lim = kind == DEXAN_REF_METHOD ? c->method_count
                         : kind == DEXAN_REF_FIELD  ? c->field_count
                         : kind == DEXAN_REF_TYPE   ? c->type_count : c->string_count;
            if (idx < lim && fn && fn(user, kind, idx)) return 1;
        }
        i += w;
    }
    return 0;
}

/* ---- reference index ---------------------------------------------------- */

struct dex_refs { dex_ctx *ctx; };

dex_refs *dex_refs_open(const uint8_t *data, size_t size) {
    if (!data || !dexan_validate(data, size)) return NULL;
    dex_ctx *c = dex_parse(data, size);
    if (!c) return NULL;
    dex_refs *r = calloc(1, sizeof(*r));
    if (!r) { dex_free(c); return NULL; }
    r->ctx = c;
    return r;
}

void dex_refs_close(dex_refs *r) {
    if (!r) return;
    dex_free(r->ctx);
    free(r);
}

static int find_method(dex_refs *r, const char *sig, uint32_t *out) {
    int suffix = strstr(sig, "->") == NULL;
    for (uint32_t i = 0; i < r->ctx->method_count; i++) {
        char *s = dexan_method_sig(r->ctx, i);
        if (!s) continue;
        const char *tail = suffix ? strstr(s, "->") : NULL;
        int hit = suffix ? (tail && strcmp(tail + 2, sig) == 0)
                         : strcmp(s, sig) == 0;
        free(s);
        if (hit) { *out = i; return 1; }
    }
    return 0;
}

typedef struct {
    uint32_t target, count, caller;
    uint32_t *list;
    int n, cap;
} scan_ctx;

static int on_caller(void *u, int kind, uint32_t idx) {
    scan_ctx *s = (scan_ctx *)u;
    if (kind != DEXAN_REF_METHOD || idx != s->target) return 0;
    s->count++;
    if (!s->list) return 0;             /* counting mode: whole stream */
    for (int i = 0; i < s->n; i++)
        if (s->list[i] == s->caller) return 1;
    if (s->n < s->cap) s->list[s->n++] = s->caller;
    return 1;                           /* distinct caller found: next method */
}

static void scan_callers(dex_refs *r, scan_ctx *s) {
    dex_ctx *c = r->ctx;
    for (uint32_t i = 0; i < c->class_count; i++) {
        dex_class *k = &c->classes[i];
        for (int pass = 0; pass < 2; pass++) {
            int n = pass ? k->virtual_count : k->direct_count;
            dex_method_enc *me = pass ? k->virtual : k->direct;
            for (int j = 0; j < n; j++) {
                dexan_code ci;
                if (!me[j].code_off || !dexan_code_read(c, me[j].code_off, &ci))
                    continue;
                s->caller = me[j].method_idx;
                dexan_scan_refs(c, &ci, on_caller, s);
                if (s->list && s->n >= s->cap) return;
            }
        }
    }
}

static int clamp_limit(int limit) {
    if (limit <= 0) return 100;
    return limit > 1000 ? 1000 : limit;
}

int dex_refs_method_callers(dex_refs *r, const char *method_sig, uint32_t *out_count) {
    if (!r || !method_sig || !out_count) return -1;
    *out_count = 0;
    uint32_t mi;
    if (!find_method(r, method_sig, &mi)) return 0;
    scan_ctx s = { .target = mi };
    scan_callers(r, &s);
    *out_count = s.count;
    return 0;
}

char *dex_refs_callers_json(dex_refs *r, const char *method_sig, int limit) {
    if (!r || !method_sig) return NULL;
    uint32_t mi;
    if (!find_method(r, method_sig, &mi)) return strdup("[]");
    int cap = clamp_limit(limit);
    scan_ctx s = { .target = mi, .cap = cap };
    s.list = malloc((size_t)cap * sizeof(uint32_t));
    if (!s.list) return NULL;
    scan_callers(r, &s);
    dexan_buf b;
    dexan_buf_init(&b);
    dexan_buf_add(&b, "[");
    int emitted = 0;
    for (int i = 0; i < s.n; i++) {
        char *sig = dexan_method_sig(r->ctx, s.list[i]);
        if (!sig) continue;
        if (emitted++) dexan_buf_add(&b, ",");
        dexan_buf_json(&b, sig);
        free(sig);
    }
    dexan_buf_add(&b, "]");
    free(s.list);
    return dexan_buf_take(&b);
}

char *dex_refs_find_methods(dex_refs *r, const char *q, int limit) {
    if (!r || !q || !q[0]) return NULL;
    int cap = clamp_limit(limit);
    dexan_buf b;
    dexan_buf_init(&b);
    dexan_buf_add(&b, "[");
    int n = 0;
    for (uint32_t i = 0; i < r->ctx->method_count && n < cap; i++) {
        char *sig = dexan_method_sig(r->ctx, i);
        if (!sig) continue;
        if (strstr(sig, q)) {
            if (n) dexan_buf_add(&b, ",");
            dexan_buf_json(&b, sig);
            n++;
        }
        free(sig);
    }
    dexan_buf_add(&b, "]");
    return dexan_buf_take(&b);
}

typedef struct {
    uint32_t *ids;
    int n, cap;
} callee_ctx;

static int on_callee(void *u, int kind, uint32_t idx) {
    callee_ctx *s = (callee_ctx *)u;
    if (kind != DEXAN_REF_METHOD) return 0;
    for (int i = 0; i < s->n; i++)
        if (s->ids[i] == idx) return 0;
    if (s->n < s->cap) s->ids[s->n++] = idx;
    return s->n >= s->cap;
}

char *dex_refs_callees_json(dex_refs *r, const char *class_desc, int limit) {
    if (!r || !class_desc) return NULL;
    dex_ctx *c = r->ctx;
    uint32_t ci = UINT32_MAX;
    for (uint32_t i = 0; i < c->class_count; i++)
        if (strcmp(dexan_type_desc(c, c->classes[i].class_idx), class_desc) == 0) {
            ci = i; break;
        }
    if (ci == UINT32_MAX) return strdup("[]");
    int budget = clamp_limit(limit);
    dex_class *k = &c->classes[ci];
    dexan_buf b;
    dexan_buf_init(&b);
    dexan_buf_add(&b, "[");
    int first = 1;
    for (int pass = 0; pass < 2 && budget > 0; pass++) {
        int n = pass ? k->virtual_count : k->direct_count;
        dex_method_enc *me = pass ? k->virtual : k->direct;
        for (int j = 0; j < n && budget > 0; j++) {
            char *caller = dexan_method_sig(c, me[j].method_idx);
            if (!caller) continue;
            callee_ctx s = { .cap = budget };
            s.ids = malloc((size_t)budget * sizeof(uint32_t));
            if (!s.ids) { free(caller); goto done; }
            dexan_code code;
            if (me[j].code_off && dexan_code_read(c, me[j].code_off, &code))
                dexan_scan_refs(c, &code, on_callee, &s);
            if (!first) dexan_buf_add(&b, ",");
            first = 0;
            dexan_buf_add(&b, "{\"method\":");
            dexan_buf_json(&b, caller);
            dexan_buf_add(&b, ",\"callees\":[");
            int emitted = 0;
            for (int i = 0; i < s.n; i++) {
                char *sig = dexan_method_sig(c, s.ids[i]);
                if (!sig) continue;
                if (emitted++) dexan_buf_add(&b, ",");
                dexan_buf_json(&b, sig);
                free(sig);
            }
            dexan_buf_add(&b, "]}");
            budget -= s.n;
            free(s.ids);
            free(caller);
        }
    }
done:
    dexan_buf_add(&b, "]");
    return dexan_buf_take(&b);
}
