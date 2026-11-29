#include "format_dex_internal.h"
#include <stdlib.h>
#include <string.h>

/* Implemented in format_dex_guard.c (kept separate to keep this file small). */
int dex_guard_image(const uint8_t *data, size_t size);
int dex_guard_uleb(const uint8_t **p, const uint8_t *end, uint32_t *v);
int dex_parse_types(dex_ctx *ctx);
int dex_parse_protos(dex_ctx *ctx);
int dex_parse_fields(dex_ctx *ctx);
int dex_parse_methods(dex_ctx *ctx);
void dex_free(dex_ctx *ctx);

static uint16_t r16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t r32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Public unbounded reader retained for the other format_dex_* modules. */
int dex_read_uleb128(const uint8_t *data, uint32_t *val) {
    *val = 0; int shift = 0, i = 0;
    while (1) {
        *val |= (uint32_t)(data[i] & 0x7F) << shift;
        if (!(data[i++] & 0x80)) break;
        shift += 7;
    }
    return i;
}

static char *read_dex_string(const uint8_t *data, size_t size, uint32_t off) {
    if (off >= size) return NULL;
    const uint8_t *p = data + off, *end = data + size;
    uint32_t len;
    if (!dex_guard_uleb(&p, end, &len)) return NULL;
    /* len counts UTF-16 units, not bytes: the MUTF-8 data runs to its NUL. */
    (void)len;
    const uint8_t *nul = memchr(p, 0, (size_t)(end - p));
    if (!nul) return NULL;
    size_t blen = (size_t)(nul - p);
    if (blen == SIZE_MAX) return NULL;
    char *s = malloc(blen + 1);
    if (!s) return NULL;
    memcpy(s, p, blen);
    s[blen] = '\0';
    return s;
}

static int parse_dex_strings(dex_ctx *ctx) {
    if (!ctx->string_count) return 0;
    ctx->sp.count = (int)ctx->string_count;
    ctx->sp.cap = (int)ctx->string_count;
    /* calloc so a failure halfway leaves NULL entries dex_free can skip. */
    ctx->sp.strings = calloc(ctx->string_count, sizeof(char *));
    if (!ctx->sp.strings) return -1;
    for (uint32_t i = 0; i < ctx->string_count; i++) {
        char *s = read_dex_string(ctx->data, ctx->size, ctx->string_ids[i]);
        if (!s) s = strdup("");
        if (!s) return -1;
        ctx->sp.strings[i] = s;
    }
    return 0;
}

/* A code_item and its optional try/handler prefix must fit the image. */
static int code_ok(dex_ctx *ctx, uint32_t off) {
    if (!off) return 1;
    if ((size_t)off > ctx->size || ctx->size - off < 16) return 0;
    uint32_t tries = r16(ctx->data + off + 6);
    uint32_t n = r32(ctx->data + off + 12);
    if (n > (ctx->size - off - 16) / 2) return 0;
    size_t end = (size_t)off + 16 + (size_t)n * 2;
    if (tries) {
        if (n & 1) end += 2;
        if (end > ctx->size || (uint64_t)tries * 8 > ctx->size - end) return 0;
        end += (size_t)tries * 8;
        if (end >= ctx->size) return 0;      /* handler list needs a byte */
    }
    return 1;
}

static int read_field_enc(dex_ctx *ctx, const uint8_t **pp, uint32_t *prev,
                          dex_field_enc *out) {
    const uint8_t *end = ctx->data + ctx->size;
    uint32_t diff;
    if (!dex_guard_uleb(pp, end, &diff) ||
        !dex_guard_uleb(pp, end, &out->access_flags)) return -1;
    if (diff > UINT32_MAX - *prev) return -1;
    *prev += diff;
    if (*prev >= ctx->field_count) return -1;
    out->field_idx = *prev;
    return 0;
}

static int read_method_enc(dex_ctx *ctx, const uint8_t **pp, uint32_t *prev,
                           dex_method_enc *out) {
    const uint8_t *end = ctx->data + ctx->size;
    uint32_t diff;
    if (!dex_guard_uleb(pp, end, &diff) ||
        !dex_guard_uleb(pp, end, &out->access_flags) ||
        !dex_guard_uleb(pp, end, &out->code_off)) return -1;
    if (diff > UINT32_MAX - *prev) return -1;
    *prev += diff;
    if (*prev >= ctx->method_count || !code_ok(ctx, out->code_off)) return -1;
    out->method_idx = *prev;
    return 0;
}

static int parse_class_data(dex_ctx *ctx, dex_class *cls) {
    cls->direct = cls->virtual = NULL;
    cls->static_fields = cls->instance_fields = NULL;
    if (!cls->class_data_off) return 0;
    if (cls->class_data_off >= ctx->size) return -1;

    const uint8_t *p = ctx->data + cls->class_data_off;
    const uint8_t *end = ctx->data + ctx->size;
    uint32_t sf, inf, dm, vm;
    if (!dex_guard_uleb(&p, end, &sf) || !dex_guard_uleb(&p, end, &inf) ||
        !dex_guard_uleb(&p, end, &dm) || !dex_guard_uleb(&p, end, &vm))
        return -1;
    /* Counts cannot exceed their id pools, and each entry needs >=2/3 bytes;
     * this caps allocations before anything is reserved. */
    if ((uint64_t)sf + inf > ctx->field_count ||
        (uint64_t)dm + vm > ctx->method_count ||
        (uint64_t)sf + inf > (size_t)(end - p) / 2 ||
        (uint64_t)dm + vm > (size_t)(end - p) / 3) return -1;
    cls->static_count = (int)sf;
    cls->instance_count = (int)inf;
    cls->direct_count = (int)dm;
    cls->virtual_count = (int)vm;

    uint32_t prev = 0;
    if (sf) {
        cls->static_fields = calloc(sf, sizeof(dex_field_enc));
        if (!cls->static_fields) return -1;
        for (uint32_t i = 0; i < sf; i++)
            if (read_field_enc(ctx, &p, &prev, &cls->static_fields[i]))
                return -1;
    }
    prev = 0;
    if (inf) {
        cls->instance_fields = calloc(inf, sizeof(dex_field_enc));
        if (!cls->instance_fields) return -1;
        for (uint32_t i = 0; i < inf; i++)
            if (read_field_enc(ctx, &p, &prev, &cls->instance_fields[i]))
                return -1;
    }
    prev = 0;
    if (dm) {
        cls->direct = calloc(dm, sizeof(dex_method_enc));
        if (!cls->direct) return -1;
        for (uint32_t i = 0; i < dm; i++)
            if (read_method_enc(ctx, &p, &prev, &cls->direct[i])) return -1;
    }
    prev = 0;
    if (vm) {
        cls->virtual = calloc(vm, sizeof(dex_method_enc));
        if (!cls->virtual) return -1;
        for (uint32_t i = 0; i < vm; i++)
            if (read_method_enc(ctx, &p, &prev, &cls->virtual[i])) return -1;
    }
    return 0;
}

dex_ctx *dex_parse(const uint8_t *data, size_t size) {
    if (!data || size < 0x70) return NULL;
    uint32_t m0 = r32(data), m1 = r32(data + 4);
    if (m0 != 0x0A786564) return NULL;
    /* "dex\n" + three digits + NUL; ART accepts 035, 037, 038, 039, 040. */
    if (((m1 >> 24) & 0xFFu) != 0x00u) return NULL;
    uint32_t ver = 0;
    for (int i = 0; i < 3; i++) {
        uint32_t d = (m1 >> (8 * i)) & 0xFFu;
        if (d < '0' || d > '9') return NULL;
        ver = ver * 10 + (d - '0');
    }
    if (ver != 35 && ver != 37 && ver != 38 && ver != 39 && ver != 40)
        return NULL;
    if (!dex_guard_image(data, size)) return NULL;

    dex_ctx *ctx = calloc(1, sizeof(dex_ctx));
    if (!ctx) return NULL;
    ctx->data = data;
    ctx->size = size;

    uint32_t siz, sio, tiz, tio, piz, pio;
    uint32_t fiz, fio, miz, mio, ciz, cio;
    siz = r32(data + 56); sio = r32(data + 60);
    tiz = r32(data + 64); tio = r32(data + 68);
    piz = r32(data + 72); pio = r32(data + 76);
    fiz = r32(data + 80); fio = r32(data + 84);
    miz = r32(data + 88); mio = r32(data + 92);
    ciz = r32(data + 96); cio = r32(data + 100);

    ctx->string_count = siz;
    ctx->string_ids_off = sio;
    ctx->type_count = tiz;
    ctx->type_ids_off = tio;
    ctx->proto_count = piz;
    ctx->proto_ids_off = pio;
    ctx->field_count = fiz;
    ctx->field_ids_off = fio;
    ctx->method_count = miz;
    ctx->method_ids_off = mio;
    ctx->class_count = ciz;
    ctx->class_defs_off = cio;

    if (siz) {
        ctx->string_ids = calloc(siz, sizeof(uint32_t));
        if (!ctx->string_ids) goto fail;
        for (uint32_t i = 0; i < siz; i++)
            ctx->string_ids[i] = r32(data + sio + (size_t)i * 4);
    }

    if (parse_dex_strings(ctx) || dex_parse_types(ctx) ||
        dex_parse_protos(ctx) || dex_parse_fields(ctx) ||
        dex_parse_methods(ctx)) goto fail;

    if (ciz) {
        ctx->classes = calloc(ciz, sizeof(dex_class));
        if (!ctx->classes) goto fail;
        for (uint32_t i = 0; i < ciz; i++) {
            uint32_t co = cio + i * 0x20;
            dex_class *k = &ctx->classes[i];
            k->class_idx = r32(data + co);
            k->access_flags = r32(data + co + 4);
            k->superclass_idx = r32(data + co + 8);
            k->interfaces_off = r32(data + co + 12);
            k->source_file_idx = r32(data + co + 16);
            k->annotations_off = r32(data + co + 20);
            k->class_data_off = r32(data + co + 24);
            k->static_values_off = r32(data + co + 28);
            if (parse_class_data(ctx, k)) goto fail;
        }
    }
    return ctx;
fail:
    dex_free(ctx);
    return NULL;
}

void dex_free(dex_ctx *ctx) {
    if (!ctx) return;
    free(ctx->string_ids);
    free(ctx->type_ids);
    free(ctx->protos);
    free(ctx->fields);
    free(ctx->methods);
    if (ctx->sp.strings) {
        for (int i = 0; i < ctx->sp.count; i++) free(ctx->sp.strings[i]);
        free(ctx->sp.strings);
    }
    if (ctx->classes) {
        for (uint32_t i = 0; i < ctx->class_count; i++) {
            free(ctx->classes[i].direct);
            free(ctx->classes[i].virtual);
            free(ctx->classes[i].static_fields);
            free(ctx->classes[i].instance_fields);
        }
        free(ctx->classes);
    }
    free(ctx);
}
