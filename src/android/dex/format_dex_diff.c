/* DEX semantic diff and the hostile-input validation pass.  See
 * dex_analysis.h for the API and the meaning of each counter. */
#define DEX_ANALYSIS_INTERNAL
#include "format_dex_internal.h"
#include "dex_analysis.h"

#include <stdlib.h>
#include <string.h>

/* ---- validation (runs before the legacy parser) ------------------------- */

static int fit(size_t size, uint32_t off, uint32_t count, size_t elem) {
    return off <= size && (uint64_t)count * elem <= size - off;
}

static int walk_class_data(const uint8_t *data, size_t size, uint32_t off) {
    if (!off) return 1;
    if (off >= size) return 0;
    const uint8_t *p = data + off, *end = data + size;
    uint32_t sf, inf, dm, vm, x;
    if (!dexan_uleb(&p, end, &sf) || !dexan_uleb(&p, end, &inf) ||
        !dexan_uleb(&p, end, &dm) || !dexan_uleb(&p, end, &vm)) return 0;
    uint64_t total = (uint64_t)sf + inf + dm + vm;
    if (total > 262144) return 0;
    for (uint64_t i = 0; i < (uint64_t)sf + inf; i++)
        if (!dexan_uleb(&p, end, &x) || !dexan_uleb(&p, end, &x)) return 0;
    for (uint64_t i = 0; i < (uint64_t)dm + vm; i++)
        if (!dexan_uleb(&p, end, &x) || !dexan_uleb(&p, end, &x) ||
            !dexan_uleb(&p, end, &x)) return 0;
    return 1;
}

int dexan_validate(const uint8_t *data, size_t size) {
    if (!data || size < 0x70 || size > 0xffffffffu || memcmp(data, "dex\n", 4) != 0)
        return 0;
    uint32_t hdr = dexan_rd32(data + 36);
    if (hdr < 0x70 || hdr > size) return 0;
    uint32_t siz = dexan_rd32(data + 56), sio = dexan_rd32(data + 60);
    uint32_t tiz = dexan_rd32(data + 64), tio = dexan_rd32(data + 68);
    uint32_t piz = dexan_rd32(data + 72), pio = dexan_rd32(data + 76);
    uint32_t fiz = dexan_rd32(data + 80), fio = dexan_rd32(data + 84);
    uint32_t miz = dexan_rd32(data + 88), mio = dexan_rd32(data + 92);
    uint32_t ciz = dexan_rd32(data + 96), cio = dexan_rd32(data + 100);
    if (!fit(size, sio, siz, 4) || !fit(size, tio, tiz, 4) ||
        !fit(size, pio, piz, 12) || !fit(size, fio, fiz, 8) ||
        !fit(size, mio, miz, 8) || !fit(size, cio, ciz, 32)) return 0;
    for (uint32_t i = 0; i < siz; i++) {
        uint32_t off = dexan_rd32(data + sio + (size_t)i * 4);
        if (off >= size) return 0;
        const uint8_t *p = data + off, *end = data + size;
        uint32_t len;
        if (!dexan_uleb(&p, end, &len) || !memchr(p, 0, size - (size_t)(p - data)))
            return 0;
    }
    for (uint32_t i = 0; i < ciz; i++) {
        uint32_t off = dexan_rd32(data + cio + (size_t)i * 32 + 24);
        if (!walk_class_data(data, size, off)) return 0;
    }
    return 1;
}

/* ---- diff --------------------------------------------------------------- */

typedef struct { const char *desc; uint32_t idx; } cls_ent;
typedef struct { char *sig; uint32_t code_off; } mem_ent;

typedef struct { uint32_t total, shown; dexan_buf b; } ex_list;

typedef struct {
    ex_list ca, cr, ma, mr, mc, fa, fr;
} diff_acc;

static void ex_init(ex_list *l) {
    memset(l, 0, sizeof(*l));
    dexan_buf_init(&l->b);
}

static void ex_add(ex_list *l, const char *s) {
    l->total++;
    if (l->shown >= 50 || !s) return;
    if (l->shown++) dexan_buf_add(&l->b, ",");
    dexan_buf_json(&l->b, s);
}

static int cls_cmp(const void *a, const void *b) {
    return strcmp(((const cls_ent *)a)->desc, ((const cls_ent *)b)->desc);
}

static cls_ent *class_list(dex_ctx *c, uint32_t *out_n) {
    *out_n = 0;
    if (!c->class_count) return NULL;
    cls_ent *a = malloc((size_t)c->class_count * sizeof(*a));
    if (!a) return NULL;
    for (uint32_t i = 0; i < c->class_count; i++) {
        const char *d = dexan_type_desc(c, c->classes[i].class_idx);
        if (!d[0]) continue;
        a[*out_n].desc = d;
        a[*out_n].idx = i;
        (*out_n)++;
    }
    if (*out_n > 1) qsort(a, *out_n, sizeof(*a), cls_cmp);
    return a;
}

static int mem_cmp(const void *a, const void *b) {
    return strcmp(((const mem_ent *)a)->sig, ((const mem_ent *)b)->sig);
}

static mem_ent *member_list(dex_ctx *c, dex_class *k, int fields, int *out_n) {
    int total = fields ? k->static_count + k->instance_count
                       : k->direct_count + k->virtual_count;
    *out_n = 0;
    if (total <= 0) return NULL;
    mem_ent *a = malloc((size_t)total * sizeof(*a));
    if (!a) return NULL;
    for (int pass = 0; pass < 2; pass++) {
        int n = fields ? (pass ? k->instance_count : k->static_count)
                       : (pass ? k->virtual_count : k->direct_count);
        for (int j = 0; j < n; j++) {
            char *s;
            uint32_t co = 0;
            if (fields) {
                dex_field_enc *fe = pass ? k->instance_fields : k->static_fields;
                s = dexan_field_sig(c, fe[j].field_idx);
            } else {
                dex_method_enc *me = pass ? k->virtual : k->direct;
                co = me[j].code_off;
                s = dexan_method_sig(c, me[j].method_idx);
            }
            if (!s) continue;
            a[*out_n].sig = s;
            a[*out_n].code_off = co;
            (*out_n)++;
        }
    }
    if (*out_n > 1) qsort(a, *out_n, sizeof(*a), mem_cmp);
    return a;
}

static void mem_free(mem_ent *a, int n) {
    for (int i = 0; i < n; i++) free(a[i].sig);
    free(a);
}

static void class_members(dex_ctx *c, dex_class *k, diff_acc *o, int added) {
    for (int pass = 0; pass < 2; pass++) {
        int n = pass ? k->virtual_count : k->direct_count;
        dex_method_enc *me = pass ? k->virtual : k->direct;
        for (int j = 0; j < n; j++) {
            char *s = dexan_method_sig(c, me[j].method_idx);
            ex_add(added ? &o->ma : &o->mr, s);
            free(s);
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        int n = pass ? k->instance_count : k->static_count;
        dex_field_enc *fe = pass ? k->instance_fields : k->static_fields;
        for (int j = 0; j < n; j++) {
            char *s = dexan_field_sig(c, fe[j].field_idx);
            ex_add(added ? &o->fa : &o->fr, s);
            free(s);
        }
    }
}

static void diff_members(dex_ctx *ca, dex_ctx *cb, mem_ent *a, int na,
                         mem_ent *b, int nb, int fields, diff_acc *o) {
    int i = 0, j = 0;
    while (i < na && j < nb) {
        int c = strcmp(a[i].sig, b[j].sig);
        if (c < 0) { ex_add(fields ? &o->fr : &o->mr, a[i++].sig); }
        else if (c > 0) { ex_add(fields ? &o->fa : &o->ma, b[j++].sig); }
        else {
            if (!fields && dexan_body_hash(ca, a[i].code_off) !=
                           dexan_body_hash(cb, b[j].code_off))
                ex_add(&o->mc, a[i].sig);
            i++; j++;
        }
    }
    while (i < na) ex_add(fields ? &o->fr : &o->mr, a[i++].sig);
    while (j < nb) ex_add(fields ? &o->fa : &o->ma, b[j++].sig);
}

static void emit(dexan_buf *b, const char *key, ex_list *l) {
    dexan_buf_addf(b, "\"%s\":%u,\"%s_examples\":[", key, l->total, key);
    if (l->b.p) dexan_buf_add(b, l->b.p);
    dexan_buf_add(b, "]");
}

static void acc_free(diff_acc *o) {
    ex_list *l[] = { &o->ca, &o->cr, &o->ma, &o->mr, &o->mc, &o->fa, &o->fr };
    for (size_t i = 0; i < sizeof(l) / sizeof(l[0]); i++) free(l[i]->b.p);
}

char *dex_diff_json(const uint8_t *a, size_t asz, const uint8_t *b, size_t bsz) {
    if (!a || !b || !dexan_validate(a, asz) || !dexan_validate(b, bsz)) return NULL;
    dex_ctx *ca = dex_parse(a, asz), *cb = dex_parse(b, bsz);
    if (!ca || !cb) { dex_free(ca); dex_free(cb); return NULL; }
    uint32_t na, nb;
    cls_ent *la = class_list(ca, &na), *lb = class_list(cb, &nb);
    diff_acc o;
    ex_list *lists[] = { &o.ca, &o.cr, &o.ma, &o.mr, &o.mc, &o.fa, &o.fr };
    for (size_t z = 0; z < sizeof(lists) / sizeof(lists[0]); z++) ex_init(lists[z]);
    if ((ca->class_count && !la) || (cb->class_count && !lb)) goto oom;

    uint32_t i = 0, j = 0;
    while (i < na && j < nb) {
        int cmp = strcmp(la[i].desc, lb[j].desc);
        if (cmp < 0) {
            ex_add(&o.cr, la[i].desc);
            class_members(ca, &ca->classes[la[i++].idx], &o, 0);
        } else if (cmp > 0) {
            ex_add(&o.ca, lb[j].desc);
            class_members(cb, &cb->classes[lb[j++].idx], &o, 1);
        } else {
            dex_class *ka = &ca->classes[la[i].idx], *kb = &cb->classes[lb[j].idx];
            int n1, n2;
            mem_ent *ma = member_list(ca, ka, 0, &n1);
            mem_ent *mb = member_list(cb, kb, 0, &n2);
            diff_members(ca, cb, ma, n1, mb, n2, 0, &o);
            mem_free(ma, n1);
            mem_free(mb, n2);
            ma = member_list(ca, ka, 1, &n1);
            mb = member_list(cb, kb, 1, &n2);
            diff_members(ca, cb, ma, n1, mb, n2, 1, &o);
            mem_free(ma, n1);
            mem_free(mb, n2);
            i++; j++;
        }
    }
    while (i < na) {
        ex_add(&o.cr, la[i].desc);
        class_members(ca, &ca->classes[la[i++].idx], &o, 0);
    }
    while (j < nb) {
        ex_add(&o.ca, lb[j].desc);
        class_members(cb, &cb->classes[lb[j++].idx], &o, 1);
    }

    dexan_buf out;
    dexan_buf_init(&out);
    dexan_buf_add(&out, "{\"examples_limit\":50,\"classes\":{");
    emit(&out, "added", &o.ca);
    dexan_buf_add(&out, ",");
    emit(&out, "removed", &o.cr);
    dexan_buf_add(&out, "},\"methods\":{");
    emit(&out, "added", &o.ma);
    dexan_buf_add(&out, ",");
    emit(&out, "removed", &o.mr);
    dexan_buf_add(&out, ",");
    emit(&out, "changed", &o.mc);
    dexan_buf_add(&out, "},\"fields\":{");
    emit(&out, "added", &o.fa);
    dexan_buf_add(&out, ",");
    emit(&out, "removed", &o.fr);
    dexan_buf_add(&out, "}}");
    char *res = dexan_buf_take(&out);
    acc_free(&o);
    free(la);
    free(lb);
    dex_free(ca);
    dex_free(cb);
    return res;
oom:
    acc_free(&o);
    free(la);
    free(lb);
    dex_free(ca);
    dex_free(cb);
    return NULL;
}
