#ifndef DEX_ANALYSIS_H
#define DEX_ANALYSIS_H

#include <stddef.h>
#include <stdint.h>

/* Native DEX analysis for reverse engineering.
 *
 * Every function taking `data`/`size` parses (and validates) the image on the
 * fly; the caller keeps ownership of the buffer and must keep it alive only
 * for the duration of the call (dex_refs keeps a borrowed pointer until
 * dex_refs_close).  Every returned `char *` is a malloc'd UTF-8 JSON string
 * owned by the caller (free()), or NULL when the input is not a usable DEX.
 *
 * Cost model: stats and diff are one pass each (diff builds per-class sorted
 * member lists); dex_refs_* are O(total instructions) per query - there is no
 * prebuilt hash table, by design (bounded RAM, no globals).
 */

typedef struct {
    uint32_t classes, methods, fields, strings, types, protos;
    uint32_t code_items, instructions;      /* instructions = 16-bit code units */
    uint32_t try_blocks, catch_handlers;
    uint32_t refs_method, refs_field, refs_type, refs_string; /* instruction refs */
    uint32_t largest_class_methods; char largest_class[256];
    uint32_t native_methods, abstract_methods, synchronized_methods;
} dex_stats_t;

/* Parses `data` and fills `out`.  Returns 0, or -1 when the image is not a
 * DEX this reader accepts (bad magic/version/tables/class_data). */
int dex_stats(const uint8_t *data, size_t size, dex_stats_t *out);
/* Same counters as one JSON object; malloc'd, caller frees. */
char *dex_stats_json(const uint8_t *data, size_t size);

/* Reference index.  Streaming: each query rescans the instruction stream. */
typedef struct dex_refs dex_refs;
/* Borrows `data`; returns NULL for an invalid image or OOM. */
dex_refs *dex_refs_open(const uint8_t *data, size_t size);
void dex_refs_close(dex_refs *r);
/* Number of invoke-* call sites whose target signature equals method_sig
 * ("Lpkg/Class;->name(params)ret").  When method_sig has no "->" the part
 * after "->" is matched instead ("name(params)ret").  0 call sites and a
 * successful scan both return 0; -1 is a bad argument. */
int dex_refs_method_callers(dex_refs *r, const char *method_sig, uint32_t *out_count);
/* JSON array of distinct caller method signatures, in scan order, at most
 * `limit` entries (limit <= 0 means 100, capped at 1000). */
char *dex_refs_callers_json(dex_refs *r, const char *method_sig, int limit);
/* JSON array of every method signature containing q (case-sensitive substring),
 * at most `limit` entries (limit <= 0 means 100, capped at 1000). */
char *dex_refs_find_methods(dex_refs *r, const char *q, int limit);
/* JSON array [{"method":"Lclass;->m()V","callees":["L..."...]}, ...] for the
 * methods defined by class_desc.  `limit` bounds the total callees emitted
 * (limit <= 0 means 100, capped at 1000); methods with no callee still appear
 * with an empty array until the budget is exhausted. */
char *dex_refs_callees_json(dex_refs *r, const char *class_desc, int limit);

/* Semantic diff: added/removed classes, methods and fields, plus methods whose
 * bodies changed (FNV-1a over the code item's insns and try array; debug info
 * is ignored).  Counts are exact; each category carries up to 50 examples.
 * Classes are compared by descriptor (not by DEX type index). */
char *dex_diff_json(const uint8_t *a, size_t asz, const uint8_t *b, size_t bsz);

/* ------------------------------------------------------------------------- */
/* Private helpers shared by format_dex_stats.c / _refs.c / _diff.c.  Define
 * DEX_ANALYSIS_INTERNAL before including this header.  Not part of the ABI. */
#ifdef DEX_ANALYSIS_INTERNAL

/* From formats.h / format_dex_parse.c; redeclared here because this section is
 * also usable from TUs that only include format_dex_internal.h (the legacy
 * header spells the context as an anonymous struct typedef). */
dex_ctx *dex_parse(const uint8_t *data, size_t size);
void dex_free(dex_ctx *ctx);

typedef struct {
    char *p;
    size_t len, cap;
    int oom;
} dexan_buf;

void dexan_buf_init(dexan_buf *b);
void dexan_buf_add(dexan_buf *b, const char *s);
void dexan_buf_addf(dexan_buf *b, const char *fmt, ...);
/* Appends s as a JSON string literal (bytes >= 0x7f become \u00XX, so the
 * result is always valid ASCII JSON even for Modified UTF-8). */
void dexan_buf_json(dexan_buf *b, const char *s);
/* Returns the buffer (malloc'd) and resets b; NULL on allocation failure. */
char *dexan_buf_take(dexan_buf *b);

/* Bounds-checked views into the parsed tables. */
const char *dexan_type_desc(dex_ctx *c, uint32_t type_idx);
/* "Lpkg/Class;->name(params)ret" / "Lpkg/Class;->name:Type", or NULL when
 * an index is invalid.  Caller frees. */
char *dexan_method_sig(dex_ctx *c, uint32_t method_idx);
char *dexan_field_sig(dex_ctx *c, uint32_t field_idx);

/* A validated code_item.  All pointers borrow the mapped image. */
typedef struct {
    const uint8_t *insns;       /* insns array, 16-bit units */
    uint32_t insns_size;        /* units */
    uint32_t tries_size;
    const uint8_t *tries;       /* try_item[tries_size] */
    const uint8_t *handlers;    /* encoded_catch_handler_list (tries_size>0) */
} dexan_code;

/* 1 on success.  code_off == 0 is reported as failure (no body). */
int dexan_code_read(dex_ctx *c, uint32_t code_off, dexan_code *out);

enum {
    DEXAN_REF_METHOD = 1,
    DEXAN_REF_FIELD,
    DEXAN_REF_TYPE,
    DEXAN_REF_STRING
};

static inline uint16_t dexan_rd16(const void *p) {
    const uint8_t *b = (const uint8_t *)p;
    return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

static inline uint32_t dexan_rd32(const void *p) {
    const uint8_t *b = (const uint8_t *)p;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

/* Width of a normal instruction in 16-bit code units (payloads are handled by
 * the scanner itself). */
static inline uint32_t dexan_width_of(uint8_t op) {
    if ((op >= 0x2d && op <= 0x3d) || (op >= 0x44 && op <= 0x51) ||
        (op >= 0x52 && op <= 0x6d) || (op >= 0x90 && op <= 0xaf) ||
        (op >= 0xd0 && op <= 0xe2)) return 2;
    if ((op >= 0x6e && op <= 0x72) || (op >= 0x74 && op <= 0x78)) return 3;
    switch (op) {
    case 0x02: case 0x05: case 0x08: case 0x13: case 0x15: case 0x16:
    case 0x19: case 0x1a: case 0x1c: case 0x1f: case 0x20: case 0x22:
    case 0x23: case 0x29: case 0xfe: case 0xff: return 2;
    case 0x03: case 0x06: case 0x09: case 0x14: case 0x17: case 0x1b:
    case 0x24: case 0x25: case 0x26: case 0x2a: case 0x2b: case 0x2c: return 3;
    case 0x18: return 5;
    case 0xfa: case 0xfb: case 0xfc: case 0xfd: return 4;
    default: return 1;
    }
}

/* Reference kind carried in the second code unit, or 0. */
static inline int dexan_ref_kind(uint8_t op) {
    if (op >= 0x52 && op <= 0x6d) return DEXAN_REF_FIELD;
    if ((op >= 0x6e && op <= 0x72) || (op >= 0x74 && op <= 0x78) ||
        op == 0xfa || op == 0xfb) return DEXAN_REF_METHOD;
    if (op == 0x1a || op == 0x1b) return DEXAN_REF_STRING;
    switch (op) {
    case 0x1c: case 0x1f: case 0x20: case 0x22: case 0x23:
    case 0x24: case 0x25: return DEXAN_REF_TYPE;
    default: return 0;
    }
}

/* Called for every operand whose index is in range.  Return non-zero to stop. */
typedef int (*dexan_ref_fn)(void *user, int kind, uint32_t idx);
/* Decodes the instruction stream (payload pseudo-instructions are skipped),
 * reporting method/field/type/string references.  Returns 1 when stopped by
 * the callback, else 0. */
int dexan_scan_refs(dex_ctx *c, const dexan_code *ci, dexan_ref_fn fn, void *user);

/* Bounds-checked ULEB128 (<= 5 bytes, no 32-bit overflow).  1 on success. */
int dexan_uleb(const uint8_t **p, const uint8_t *end, uint32_t *v);

/* Header/table/class-data sanity pass run before dex_parse() so a hostile
 * image cannot walk the legacy parser past its buffer.  1 when safe. */
int dexan_validate(const uint8_t *data, size_t size);

#include <stdlib.h>
#include <string.h>

static inline uint64_t dexan_fnv(const uint8_t *p, size_t n, uint64_t h) {
    while (n--) { h ^= *p++; h *= 1099511628211ull; }
    return h;
}

/* Body hash normalized against table reordering: reference operands are
 * replaced by the referenced method/field/type/string text, so adding an
 * unrelated method does not make every existing body look changed.  Raw
 * opcode/register/immediate words still participate. */
static inline uint64_t dexan_body_hash(dex_ctx *c, uint32_t code_off) {
    dexan_code ci;
    if (!code_off || !dexan_code_read(c, code_off, &ci)) return 0;
    uint64_t h = 1469598103934665603ull;
    uint32_t n = ci.insns_size;
    const uint8_t *u = ci.insns;
    for (uint32_t i = 0; i < n; ) {
        const uint8_t *p = u + (size_t)i * 2;
        uint8_t op = p[0];
        uint16_t w0 = dexan_rd16(p);
        if (op == 0 && (w0 >> 8) >= 1 && (w0 >> 8) <= 3) {
            uint64_t skip;
            if (i + 2 > n) break;
            if ((w0 >> 8) == 1) skip = 4 + (uint64_t)dexan_rd16(p + 2) * 2;
            else if ((w0 >> 8) == 2) skip = 2 + (uint64_t)dexan_rd16(p + 2) * 4;
            else {
                if (i + 4 > n) break;
                uint64_t cnt = (uint64_t)dexan_rd16(p + 4) |
                               ((uint64_t)dexan_rd16(p + 6) << 16);
                skip = 4 + ((uint64_t)dexan_rd16(p + 2) * cnt + 1) / 2;
            }
            if (skip > (uint64_t)(n - i)) break;
            h = dexan_fnv(p, (size_t)skip * 2, h);
            i += (uint32_t)skip;
            continue;
        }
        uint32_t w = dexan_width_of(op);
        if (w > n - i) break;
        int kind = dexan_ref_kind(op);
        if (!kind || w < 2) {
            h = dexan_fnv(p, (size_t)w * 2, h);
            i += w;
            continue;
        }
        uint32_t idx = dexan_rd16(p + 2);
        if (op == 0x1b) idx |= (uint32_t)dexan_rd16(p + 4) << 16;
        h = dexan_fnv(p, 2, h);                 /* opcode + register byte */
        char *sig = NULL;
        const char *s = "";
        if (kind == DEXAN_REF_METHOD) { sig = dexan_method_sig(c, idx); if (sig) s = sig; }
        else if (kind == DEXAN_REF_FIELD) { sig = dexan_field_sig(c, idx); if (sig) s = sig; }
        else if (kind == DEXAN_REF_TYPE) s = dexan_type_desc(c, idx);
        else if (idx < c->string_count && idx < (uint32_t)c->sp.count && c->sp.strings[idx])
            s = c->sp.strings[idx];
        h = dexan_fnv((const uint8_t *)s, strlen(s), h);
        free(sig);
        if (op != 0x1b && w > 2) h = dexan_fnv(p + 4, (size_t)(w - 2) * 2, h);
        i += w;
    }
    if (ci.tries_size) h = dexan_fnv(ci.tries, (size_t)ci.tries_size * 8, h);
    return h;
}

#endif /* DEX_ANALYSIS_INTERNAL */
#endif /* DEX_ANALYSIS_H */
