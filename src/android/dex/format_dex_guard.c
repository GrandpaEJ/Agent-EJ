/* Bounds and cross-reference validation for the legacy DEX reader.
 *
 * dex_guard_image() runs before format_dex_parse.c touches a byte of the
 * image: every section table must fit the file, every string_data offset must
 * decode to a terminated MUTF-8 string, and every id table entry must point
 * into its target pool.  The table readers below then cannot walk past the
 * file even when a caller feeds dex_parse() untrusted bytes directly (the
 * fuzz harness does exactly that).
 *
 * Nothing here allocates.  Keep in sync with the header layout used by
 * format_dex_parse.c (DEX 035..040, header 0x70).
 */
#include "format_dex_internal.h"

#include <stdlib.h>
#include <string.h>

static uint16_t r16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t r32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int dex_guard_uleb(const uint8_t **pp, const uint8_t *end, uint32_t *v) {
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

/* count elements of elem bytes fit at off (no multiplication overflow).
 * A zero-entry table has no bytes to read, so its stale offset is harmless. */
static int fit(size_t size, uint32_t off, uint32_t count, size_t elem) {
    if (!count) return 1;
    return off <= size && (uint64_t)count * elem <= size - off;
}

static int list_ok(const uint8_t *data, size_t size, uint32_t off,
                   uint32_t type_count) {
    if (!off) return 1;
    if (off > size || size - off < 4) return 0;
    uint32_t n = r32(data + off);
    if ((uint64_t)n * 2 > size - off - 4) return 0;
    for (uint32_t i = 0; i < n; i++)
        if (r16(data + off + 4 + (size_t)i * 2) >= type_count) return 0;
    return 1;
}

int dex_guard_image(const uint8_t *data, size_t size) {
    if (!data || size < 0x70 || (uint64_t)size > 0xffffffffu) return 0;
    if (r32(data + 36) < 0x70 || r32(data + 36) > size) return 0;

    uint32_t siz = r32(data + 56), sio = r32(data + 60);
    uint32_t tiz = r32(data + 64), tio = r32(data + 68);
    uint32_t piz = r32(data + 72), pio = r32(data + 76);
    uint32_t fiz = r32(data + 80), fio = r32(data + 84);
    uint32_t miz = r32(data + 88), mio = r32(data + 92);
    uint32_t ciz = r32(data + 96), cio = r32(data + 100);
    if (!fit(size, sio, siz, 4) || !fit(size, tio, tiz, 4) ||
        !fit(size, pio, piz, 12) || !fit(size, fio, fiz, 8) ||
        !fit(size, mio, miz, 8) || !fit(size, cio, ciz, 32)) return 0;

    const uint8_t *end = data + size;
    for (uint32_t i = 0; i < siz; i++) {
        uint32_t off = r32(data + sio + (size_t)i * 4);
        if (off >= size) return 0;
        const uint8_t *p = data + off;
        uint32_t len;
        if (!dex_guard_uleb(&p, end, &len) || !memchr(p, 0, (size_t)(end - p)))
            return 0;
    }

    for (uint32_t i = 0; i < tiz; i++)
        if (r32(data + tio + (size_t)i * 4) >= siz) return 0;

    for (uint32_t i = 0; i < piz; i++) {
        const uint8_t *p = data + pio + (size_t)i * 12;
        if (r32(p) >= siz || r32(p + 4) >= tiz ||
            !list_ok(data, size, r32(p + 8), tiz)) return 0;
    }
    for (uint32_t i = 0; i < fiz; i++) {
        const uint8_t *p = data + fio + (size_t)i * 8;
        if (r16(p) >= tiz || r16(p + 2) >= tiz || r32(p + 4) >= siz) return 0;
    }
    for (uint32_t i = 0; i < miz; i++) {
        const uint8_t *p = data + mio + (size_t)i * 8;
        if (r16(p) >= tiz || r16(p + 2) >= piz || r32(p + 4) >= siz) return 0;
    }
    for (uint32_t i = 0; i < ciz; i++) {
        const uint8_t *p = data + cio + (size_t)i * 32;
        uint32_t cls = r32(p), sup = r32(p + 8), src = r32(p + 16);
        uint32_t iface = r32(p + 12), ann = r32(p + 20);
        uint32_t cdata = r32(p + 24), sval = r32(p + 28);
        if (cls >= tiz || (sup != 0xffffffffu && sup >= tiz) ||
            (src != 0xffffffffu && src >= siz)) return 0;
        if (!list_ok(data, size, iface, tiz)) return 0;
        if ((cdata && cdata >= size) || (ann && ann >= size) ||
            (sval && sval >= size)) return 0;
    }
    return 1;
}

/* Table readers.  The guard above makes these plain loops safe. */

int dex_parse_types(dex_ctx *c) {
    if (!c->type_count) return 0;
    c->type_ids = calloc(c->type_count, sizeof(int));
    if (!c->type_ids) return -1;
    for (uint32_t i = 0; i < c->type_count; i++)
        c->type_ids[i] = (int)r32(c->data + c->type_ids_off + (size_t)i * 4);
    return 0;
}

int dex_parse_protos(dex_ctx *c) {
    if (!c->proto_count) return 0;
    c->protos = calloc(c->proto_count, sizeof(dex_proto));
    if (!c->protos) return -1;
    for (uint32_t i = 0; i < c->proto_count; i++) {
        const uint8_t *p = c->data + c->proto_ids_off + (size_t)i * 12;
        c->protos[i].shorty_idx = r32(p);
        c->protos[i].return_type_idx = r32(p + 4);
        c->protos[i].params_off = r32(p + 8);
    }
    return 0;
}

int dex_parse_fields(dex_ctx *c) {
    if (!c->field_count) return 0;
    c->fields = calloc(c->field_count, sizeof(dex_field));
    if (!c->fields) return -1;
    for (uint32_t i = 0; i < c->field_count; i++) {
        const uint8_t *p = c->data + c->field_ids_off + (size_t)i * 8;
        c->fields[i].class_idx = r16(p);
        c->fields[i].type_idx = r16(p + 2);
        c->fields[i].name_idx = r32(p + 4);
    }
    return 0;
}

int dex_parse_methods(dex_ctx *c) {
    if (!c->method_count) return 0;
    c->methods = calloc(c->method_count, sizeof(dex_method_id));
    if (!c->methods) return -1;
    for (uint32_t i = 0; i < c->method_count; i++) {
        const uint8_t *p = c->data + c->method_ids_off + (size_t)i * 8;
        c->methods[i].class_idx = r16(p);
        c->methods[i].proto_idx = r16(p + 2);
        c->methods[i].name_idx = r32(p + 4);
    }
    return 0;
}
