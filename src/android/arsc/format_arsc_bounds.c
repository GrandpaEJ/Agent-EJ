/*
 * Structural validation for ResTable_package chunks.
 *
 * The resource-id lookup path (format_arsc_lookup.c) walks type chunks
 * directly on the mapped bytes; it trusts the offset table, the entry start
 * and every stored offset.  A package is only handed to that code after this
 * module has proved those fields are inside the package chunk, so the lookup
 * remains a zero-copy reader instead of growing its own checks.
 */
#include "format_arsc_internal.h"

#define TYPE_FLAG_SPARSE   0x01
#define TYPE_FLAG_OFFSET16 0x02

/* One ResTable_type chunk: header, offset table and every referenced entry
 * (at least the 8-byte key field the lookup reads) must be in bounds. */
static int type_chunk_ok(const uint8_t *c, uint32_t cs) {
    if (cs < 20) return 0;
    uint16_t hdr = arsc_r16(c + 2);
    if (hdr < 20 || hdr > cs) return 0;
    uint8_t flags = c[9];
    uint32_t count = arsc_r32(c + 12);
    uint32_t start = arsc_r32(c + 16);
    if (start > cs) return 0;
    uint64_t table = ((flags & TYPE_FLAG_SPARSE) == 0 &&
                      (flags & TYPE_FLAG_OFFSET16))
                         ? (uint64_t)count * 2u
                         : (uint64_t)count * 4u;
    if (table > (uint64_t)cs - hdr) return 0;

    uint32_t avail = cs - start;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t eo;
        if (flags & TYPE_FLAG_SPARSE) {
            /* Sparse slots are {uint16 index, uint16 offset/4}. */
            if ((uint64_t)i * 4u + 4u > (uint64_t)cs - hdr) return 0;
            eo = (uint64_t)arsc_r16(c + hdr + (size_t)i * 4 + 2) * 4u;
        } else if (flags & TYPE_FLAG_OFFSET16) {
            uint16_t o = arsc_r16(c + hdr + (size_t)i * 2);
            if (o == 0xFFFFu) continue;
            eo = (uint64_t)o * 4u;
        } else {
            uint32_t o = arsc_r32(c + hdr + (size_t)i * 4);
            if (o == 0xFFFFFFFFu) continue;
            eo = o;
        }
        if (eo + 8u > avail) return 0;
    }
    return 1;
}

/* Walks all nested chunks of a package; returns 0 when any type chunk that
 * lookup could touch is malformed. */
int arsc_package_chunks_ok(const uint8_t *data, uint32_t pkg_off, uint32_t cs,
                           uint16_t hdr) {
    if (!data || hdr < 8 || hdr > cs) return 0;
    uint64_t off = (uint64_t)pkg_off + hdr;
    uint64_t end = (uint64_t)pkg_off + cs;
    while (end - off >= 8u) {
        uint16_t ct = arsc_r16(data + off);
        uint32_t pcs = arsc_r32(data + off + 4);
        if (pcs < 8 || (uint64_t)pcs > end - off) return 0;
        if (ct == RES_TABLE_TYPE_TYPE &&
            !type_chunk_ok(data + off, pcs))
            return 0;
        off += pcs;
    }
    return 1;
}
