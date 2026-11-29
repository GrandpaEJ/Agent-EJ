/* Byte-level builders for the synthetic resources.arsc seeds. */
#define _POSIX_C_SOURCE 200809L

#include "fuzz_axml_arsc_internal.h"

#include <string.h>

/* Growable byte buffer used only to build the synthetic ARSC seed. */
typedef struct {
    uint8_t *p;
    size_t len, cap;
} sbuf;

static void sb_reserve(sbuf *b, size_t extra) {
    if (b->len + extra <= b->cap) return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + extra) cap *= 2;
    b->p = xrealloc(b->p, cap);
    b->cap = cap;
}

static void sb_bytes(sbuf *b, const void *p, size_t n) {
    sb_reserve(b, n);
    memcpy(b->p + b->len, p, n);
    b->len += n;
}

static void sb_u16(sbuf *b, uint16_t v) {
    uint8_t x[2] = { (uint8_t)(v & 0xff), (uint8_t)(v >> 8) };
    sb_bytes(b, x, sizeof(x));
}

static void sb_u32(sbuf *b, uint32_t v) {
    uint8_t x[4] = { (uint8_t)(v & 0xff), (uint8_t)((v >> 8) & 0xff),
                     (uint8_t)((v >> 16) & 0xff), (uint8_t)(v >> 24) };
    sb_bytes(b, x, sizeof(x));
}

static void sb_patch32(sbuf *b, size_t at, uint32_t v) {
    if (at + 4 > b->len) die("internal: patch outside buffer");
    b->p[at] = (uint8_t)(v & 0xff);
    b->p[at + 1] = (uint8_t)((v >> 8) & 0xff);
    b->p[at + 2] = (uint8_t)((v >> 16) & 0xff);
    b->p[at + 3] = (uint8_t)(v >> 24);
}

/* A UTF-8 string pool chunk, the layout aapt2 writes for small pools. */
static void sb_string_pool(sbuf *b, const char *const *strs, uint32_t count) {
    size_t start = b->len;
    sb_u16(b, 0x0001);
    sb_u16(b, 28);
    sb_u32(b, 0); /* chunk size, patched below */
    sb_u32(b, count);
    sb_u32(b, 0); /* style count */
    sb_u32(b, 1u << 8); /* UTF-8 flag */
    sb_u32(b, 28 + count * 4);
    sb_u32(b, 0); /* styles start */
    size_t offs = b->len;
    for (uint32_t i = 0; i < count; i++) sb_u32(b, 0);
    size_t data = b->len;
    for (uint32_t i = 0; i < count; i++) {
        size_t len = strlen(strs[i]);
        if (len > 0x7f) len = 0x7f;
        sb_patch32(b, offs + (size_t)i * 4, (uint32_t)(b->len - data));
        sb_bytes(b, &(uint8_t){ (uint8_t)len }, 1);
        sb_bytes(b, &(uint8_t){ (uint8_t)len }, 1);
        sb_bytes(b, strs[i], len);
        sb_bytes(b, &(uint8_t){ 0 }, 1);
    }
    while ((b->len - start) % 4 != 0) sb_bytes(b, &(uint8_t){ 0 }, 1);
    sb_patch32(b, start + 4, (uint32_t)(b->len - start));
}

typedef struct {
    uint32_t key;
    uint8_t type;
    uint32_t data;
    uint32_t parent;
    uint32_t map_count;
    const uint32_t *map_names;
    const uint8_t *map_types;
    const uint32_t *map_datas;
} seed_entry;

static size_t seed_entry_size(const seed_entry *e) {
    return e->map_count ? 16u + (size_t)e->map_count * 12u : 16u;
}

static void sb_entry(sbuf *b, const seed_entry *e) {
    if (e->map_count) {
        sb_u16(b, 16);      /* ResTable_map_entry header size */
        sb_u16(b, 0x0001);  /* FLAG_COMPLEX */
        sb_u32(b, e->key);
        sb_u32(b, e->parent);
        sb_u32(b, e->map_count);
        for (uint32_t i = 0; i < e->map_count; i++) {
            sb_u32(b, e->map_names[i]);
            sb_u16(b, 8);
            sb_u16(b, (uint16_t)((uint16_t)e->map_types[i] << 8));
            sb_u32(b, e->map_datas[i]);
        }
    } else {
        sb_u16(b, 8);
        sb_u16(b, 0);
        sb_u32(b, e->key);
        sb_u16(b, 8);
        sb_u16(b, (uint16_t)((uint16_t)e->type << 8));
        sb_u32(b, e->data);
    }
}

static void sb_type_spec(sbuf *b, uint8_t id, uint32_t count) {
    sb_u16(b, 0x0202);
    sb_u16(b, 16);
    sb_u32(b, 16 + count * 4);
    sb_u16(b, (uint16_t)((uint16_t)id | 0x0000));
    sb_u16(b, 0);
    sb_u32(b, count);
    for (uint32_t i = 0; i < count; i++) sb_u32(b, 0);
}

static void sb_config(sbuf *b, size_t cfg_len, uint8_t lang0, uint8_t lang1) {
    uint8_t cfg[64];
    memset(cfg, 0, sizeof(cfg));
    cfg[0] = (uint8_t)cfg_len;
    cfg[8] = lang0;
    cfg[9] = lang1;
    sb_bytes(b, cfg, cfg_len);
}

static void sb_type_chunk(sbuf *b, uint8_t id, uint32_t count,
                          const seed_entry *entries, int with_lang,
                          uint8_t lang0, uint8_t lang1) {
    size_t start = b->len;
    size_t header = 20 + 64;
    sb_u16(b, 0x0201);
    sb_u16(b, (uint16_t)header);
    sb_u32(b, 0); /* patched */
    sb_u16(b, (uint16_t)(id | 0x0000));
    sb_u16(b, 0); /* flags/reserved */
    sb_u32(b, count);
    sb_u32(b, (uint32_t)(header + count * 4));
    if (with_lang)
        sb_config(b, 64, lang0, lang1);
    else
        sb_config(b, 64, 0, 0);
    size_t data = b->len;
    uint32_t off = 0;
    for (uint32_t i = 0; i < count; i++) {
        sb_u32(b, off);
        off += (uint32_t)seed_entry_size(&entries[i]);
    }
    if (b->len != data + (size_t)count * 4) die("internal: offset table mismatch");
    for (uint32_t i = 0; i < count; i++) sb_entry(b, &entries[i]);
    sb_patch32(b, start + 4, (uint32_t)(b->len - start));
}

/*
 * A tiny but structurally real resources.arsc:
 *   package 0x7f, pools {"attr","string"} and {"alpha","beta","gamma","delta"}
 *   type 1 (attr)   : one complex entry
 *   type 2 (string) : three simple entries in the default config
 *   type 2 (string) : a second config ("-fr") with alpha/gamma values
 * This drives arsc_parse(), arsc_lookup_id(), arsc_build() and arsc_tr_open()
 * through every table section instead of only the 12-byte root header.
 */
blob build_arsc_synthetic(void) {
    static const char *const values[] = { "Hello", "World", "Fuzz", "Night" };
    static const char *const types[] = { "attr", "string" };
    static const char *const keys[] = { "alpha", "beta", "gamma", "delta" };

    sbuf b;
    memset(&b, 0, sizeof(b));

    size_t root = b.len;
    sb_u16(&b, 0x0002);
    sb_u16(&b, 12);
    sb_u32(&b, 0); /* root size, patched */
    sb_u32(&b, 1); /* package count */
    sb_string_pool(&b, values, 4);

    size_t pkg = b.len;
    sb_u16(&b, 0x0200);
    sb_u16(&b, 288);
    sb_u32(&b, 0); /* package size, patched */
    sb_u32(&b, 0x7f);
    /* 128 UTF-16 units of package name */
    for (int i = 0; i < 128; i++) {
        const char *name = "com.example.fuzz";
        sb_u16(&b, (uint16_t)(i < (int)strlen(name) ? (uint8_t)name[i] : 0));
    }
    size_t type_off_at = b.len;
    sb_u32(&b, 0); /* typeStrings */
    sb_u32(&b, 2); /* lastPublicType */
    size_t key_off_at = b.len;
    sb_u32(&b, 0); /* keyStrings */
    sb_u32(&b, 4); /* lastPublicKey */
    sb_u32(&b, 0); /* typeIdOffset */
    if (b.len - pkg != 288) die("internal: bad package header");

    sb_patch32(&b, type_off_at, (uint32_t)(b.len - pkg));
    sb_string_pool(&b, types, 2);
    sb_patch32(&b, key_off_at, (uint32_t)(b.len - pkg));
    sb_string_pool(&b, keys, 4);

    static const uint32_t map_names[] = { 0x7f020000u, 0x7f020001u };
    static const uint8_t map_types[] = { 0x10u, 0x10u };
    static const uint32_t map_datas[] = { 1u, 0u };
    seed_entry attr[1] = {
        { 0, 0, 0, 0, 2, map_names, map_types, map_datas }
    };
    sb_type_spec(&b, 1, 1);
    sb_type_chunk(&b, 1, 1, attr, 0, 0, 0);

    seed_entry str_def[3] = {
        { 0, 0x03u, 0u, 0, 0, NULL, NULL, NULL },
        { 1, 0x10u, 42u, 0, 0, NULL, NULL, NULL },
        { 2, 0x03u, 1u, 0, 0, NULL, NULL, NULL }
    };
    sb_type_spec(&b, 2, 3);
    sb_type_chunk(&b, 2, 3, str_def, 0, 0, 0);

    seed_entry str_fr[3] = {
        { 0, 0x03u, 2u, 0, 0, NULL, NULL, NULL },
        { 1, 0x03u, 1u, 0, 0, NULL, NULL, NULL },
        { 2, 0x03u, 3u, 0, 0, NULL, NULL, NULL }
    };
    sb_type_chunk(&b, 2, 3, str_fr, 1, 'f', 'r');

    sb_patch32(&b, pkg + 4, (uint32_t)(b.len - pkg));
    sb_patch32(&b, root + 4, (uint32_t)b.len);

    blob out;
    out.p = b.p;
    out.n = b.len;
    return out;
}

blob build_arsc_minimal(void) {
    static const uint8_t h[12] = {
        0x02, 0x00, 0x0c, 0x00, 0x0c, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00
    };
    return blob_from(h, sizeof(h));
}
