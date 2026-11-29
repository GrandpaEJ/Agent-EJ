#include "format_arsc_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

uint16_t arsc_r16(const uint8_t *p) { return p[0] | (p[1] << 8); }
uint32_t arsc_r32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

/* Implemented in format_arsc_pool.c / format_arsc_bounds.c. */
int arsc_pool_check(const uint8_t *pool, uint32_t avail, uint32_t *count_out);
int arsc_package_chunks_ok(const uint8_t *data, uint32_t pkg_off, uint32_t cs,
                           uint16_t hdr);

const char *arsc_sp_string(const uint8_t *pool, uint32_t index) {
    if (!pool) return NULL;
    if (index >= arsc_r32(pool + 8)) return NULL;
    uint32_t flags = arsc_r32(pool + 16);
    uint32_t strs_start = arsc_r32(pool + 20);
    uint32_t hdr_sz = arsc_r16(pool + 2);
    uint32_t off = arsc_r32(pool + hdr_sz + index * 4);
    const uint8_t *p = pool + strs_start + off;
    static char buf[512];
    if (flags & (1<<8)) {
        if (*p & 0x80) p += 2; else p += 1;
        if (*p & 0x80) p += 2; else p += 1;
        size_t slen = strlen((const char*)p);
        if (slen > 511) slen = 511;
        memcpy(buf, p, slen); buf[slen] = 0;
        return buf;
    }
    uint16_t len = arsc_r16(p); p += 2;
    char *out = buf;
    /* A UTF-16 unit expands to at most three bytes; keep room for the NUL. */
    for (uint16_t i = 0; i < len && (size_t)(out - buf) + 3 < sizeof(buf); i++) {
        uint16_t wc = arsc_r16(p + i*2);
        if (wc < 0x80) *out++ = (char)wc;
        else if (wc < 0x800) { *out++ = 0xC0|(wc>>6); *out++ = 0x80|(wc&0x3F); }
        else { *out++ = 0xE0|(wc>>12); *out++ = 0x80|((wc>>6)&0x3F); *out++ = 0x80|(wc&0x3F); }
    }
    *out = 0;
    return buf;
}

arsc_ctx *arsc_parse(const uint8_t *data, size_t size) {
    if (!data || size < 12) return NULL;
    uint16_t type = arsc_r16(data);
    uint16_t hdr_sz = arsc_r16(data + 2);
    uint32_t chunk_sz = arsc_r32(data + 4);
    if (type != RES_TABLE_TYPE || chunk_sz > size) return NULL;
    if (hdr_sz < 12 || hdr_sz > chunk_sz) return NULL;
    arsc_ctx *ctx = calloc(1, sizeof(arsc_ctx));
    if (!ctx) return NULL;
    ctx->data = data; ctx->size = chunk_sz;
    uint32_t off = hdr_sz;
    while (chunk_sz - off >= 8) {
        uint16_t ct = arsc_r16(data + off), chs = arsc_r16(data + off + 2);
        uint32_t cs = arsc_r32(data + off + 4);
        if (cs < 8 || cs > chunk_sz - off) break;
        if (ct == RES_STRING_POOL_TYPE && !ctx->string_pool_data) {
            uint32_t sc = 0;
            if (!arsc_pool_check(data + off, cs, &sc)) {
                arsc_free(ctx);
                return NULL;
            }
            ctx->string_pool_offset = off;
            ctx->string_pool_data = data + off;
            ctx->string_pool_size = cs;
            ctx->string_count = sc;
            ctx->is_utf8 = (arsc_r32(data + off + 16) & (1 << 8)) != 0;
            ctx->string_offsets = (const uint32_t *)(data + off + chs);
            ctx->patched = calloc(sc, sizeof(int));
            ctx->patched_strings = calloc(sc, sizeof(char *));
            ctx->string_cache = calloc(sc, sizeof(char *));
            if (sc && (!ctx->patched || !ctx->patched_strings || !ctx->string_cache)) {
                arsc_free(ctx);
                return NULL;
            }
        }
        if (ct == RES_TABLE_PACKAGE_TYPE && ctx->package_count < MAX_PACKAGES &&
            cs >= 268 && chs >= 268 && chs <= cs &&
            arsc_package_chunks_ok(data, off, cs, chs)) {
            arsc_package *pkg = &ctx->packages[ctx->package_count++];
            memset(pkg, 0, sizeof(arsc_package));
            pkg->id = data[off + 8];
            pkg->pkg_off = off;
            int ni = 0;
            for (; ni < 128; ni++) {
                uint16_t c = arsc_r16(data + off + 12 + (size_t)ni * 2);
                if (!c) break;
                pkg->name[ni] = (char)c;
            }
            pkg->name[ni < 128 ? ni : 128] = '\0';
            if (!pkg->name[0]) snprintf(pkg->name, sizeof(pkg->name), "pkg_%02x", pkg->id);
            /* typeStrings/lastPublicType/keyStrings/lastPublicKey live at
             * +268..+283; only the 288-byte header has a typeIdOffset. */
            if (cs >= 284) {
                uint32_t toff = arsc_r32(data + off + 268);
                uint32_t koff = arsc_r32(data + off + 276);
                if (toff <= cs && arsc_pool_check(data + off + toff, cs - toff, NULL)) {
                    pkg->type_pool_off = off + toff;
                    pkg->type_pool = data + pkg->type_pool_off;
                }
                if (koff <= cs && arsc_pool_check(data + off + koff, cs - koff, NULL)) {
                    pkg->key_pool_off = off + koff;
                    pkg->key_pool = data + pkg->key_pool_off;
                }
            }
            uint32_t pkg_end = off + cs;
            uint32_t poff = off + chs;
            while (pkg_end - poff >= 8) {
                uint16_t pt = arsc_r16(data + poff);
                uint32_t pcs = arsc_r32(data + poff + 4);
                if (pcs < 8 || pcs > pkg_end - poff) break;
                /* one slot per type id (its first config chunk); the lookups walk every chunk */
                int known = 0;
                if (pt == RES_TABLE_TYPE_TYPE)
                    for (int k = 0; k < pkg->type_count; k++) if (pkg->types[k].id == data[poff + 8]) known = 1;
                if (pt == RES_TABLE_TYPE_TYPE && !known && pkg->type_count < MAX_TYPES) {
                    uint8_t tid = data[poff + 8];
                    uint16_t ths = arsc_r16(data + poff + 2);
                    uint32_t ecount = arsc_r32(data + poff + 12);
                    uint32_t estart = arsc_r32(data + poff + 16);
                    int ti = pkg->type_count++;
                    pkg->types[ti].id = tid;
                    const char *tn = arsc_sp_string(pkg->type_pool, tid - 1);
                    pkg->types[ti].name = tn ? strdup(tn) : NULL;
                    pkg->types[ti].entry_count = ecount;
                    pkg->types[ti].entry_offsets = (const uint32_t *)(data + poff + ths);
                    pkg->types[ti].entry_data = data + poff + estart;
                    pkg->types[ti].key_pool = pkg->key_pool;
                    
                    // Parse attr bag entries for type 0x01 (attr) — enum/flag definitions
                    if (tid == 1 && pkg->key_pool) {
                        const uint8_t *entries = data + poff + estart;
                        uint32_t avail = pcs - estart;
                        for (uint32_t ei = 0; ei < ecount && pkg->attr_entry_count < MAX_ATTR_ENTRIES; ei++) {
                            uint32_t eo = arsc_r32(data + poff + ths + (size_t)ei * 4);
                            if (eo == 0xFFFFFFFF || (uint64_t)eo + 16u > avail) continue;
                            const uint8_t *entry = entries + eo;
                            uint16_t eflags = arsc_r16(entry + 2);
                            if (!(eflags & 0x0001)) continue;
                            uint16_t esize = arsc_r16(entry);
                            uint32_t attr_res_id = ((uint32_t)pkg->id << 24) | ((uint32_t)tid << 16) | ei;
                            // ResTable_map_entry layout: ResTable_entry(8) + parent(4) + count(4) + map_entries
                            if (esize < 16 || (uint64_t)eo + esize > avail) continue;
                            uint32_t map_count = arsc_r32(entry + 12);
                            const uint8_t *map_start = entry + esize;
                            uint32_t map_avail = avail - (eo + esize);
                            for (uint32_t mi = 0; mi < map_count && (uint64_t)mi * 8u + 8u <= map_avail; mi++) {
                                if (pkg->attr_entry_count >= MAX_ATTR_ENTRIES) break;
                                uint32_t map_name = arsc_r32(map_start + (size_t)mi * 8);
                                uint32_t map_value = arsc_r32(map_start + (size_t)mi * 8 + 4);
                                // Look up the key name for this resource ID
                                const char *val_name = arsc_lookup_id(ctx, map_name);
                                if (val_name) {
                                    arsc_attr_map *am = &pkg->attr_entries[pkg->attr_entry_count++];
                                    am->attr_id = attr_res_id;
                                    am->value = (int32_t)map_value;
                                    am->name = strdup(val_name);
                                }
                            }
                        }
                    }
                }
                poff += pcs;
            }
        }
        off += cs;
    }
    return ctx;
}

const char *arsc_attr_enum(arsc_ctx *ctx, uint32_t attr_id, int32_t value) {
    if (!ctx) return NULL;
    for (int p = 0; p < ctx->package_count; p++) {
        for (int i = 0; i < ctx->packages[p].attr_entry_count; i++) {
            if (ctx->packages[p].attr_entries[i].attr_id == attr_id &&
                ctx->packages[p].attr_entries[i].value == value)
                return ctx->packages[p].attr_entries[i].name;
        }
    }
    return NULL;
}

int arsc_attr_enum_value(arsc_ctx *ctx, uint32_t attr_id, const char *name, int32_t *out) {
    if (!ctx || !name) return 0;
    for (int p = 0; p < ctx->package_count; p++) {
        for (int i = 0; i < ctx->packages[p].attr_entry_count; i++) {
            if (ctx->packages[p].attr_entries[i].attr_id == attr_id &&
                ctx->packages[p].attr_entries[i].name &&
                strcmp(ctx->packages[p].attr_entries[i].name, name) == 0) {
                *out = ctx->packages[p].attr_entries[i].value;
                return 1;
            }
        }
    }
    return 0;
}

const char *arsc_get_type_name(arsc_ctx *ctx, uint32_t pkg_id, uint8_t type_id) {
    if (!ctx) return NULL;
    for (int p = 0; p < ctx->package_count; p++) {
        if (ctx->packages[p].id != pkg_id) continue;
        for (int t = 0; t < ctx->packages[p].type_count; t++) {
            if (ctx->packages[p].types[t].id == type_id)
                return ctx->packages[p].types[t].name;
        }
    }
    return NULL;
}

const char *arsc_get_string(arsc_ctx *ctx, uint32_t index) {
    if (!ctx || index >= ctx->string_count) return NULL;
    if (ctx->patched[index]) return ctx->patched_strings[index];
    if (ctx->string_cache[index]) return ctx->string_cache[index];
    uint32_t strs_start = arsc_r32(ctx->string_pool_data + 20);
    uint32_t off = arsc_r32((const uint8_t*)&ctx->string_offsets[index]);
    const uint8_t *p = ctx->string_pool_data + strs_start + off;
    if (ctx->is_utf8) {
        if (*p & 0x80) p += 2; else p += 1;
        if (*p & 0x80) p += 2; else p += 1;
        ctx->string_cache[index] = strdup((const char*)p);
    } else {
        uint16_t len = arsc_r16(p); p += 2;
        char *s = malloc((size_t)len * 3 + 1);
        char *out = s;
        for (uint16_t i = 0; i < len; i++) {
            uint16_t wc = arsc_r16(p + i*2);
            if (wc < 0x80) *out++ = (char)wc;
            else if (wc < 0x800) { *out++ = 0xC0|(wc>>6); *out++ = 0x80|(wc&0x3F); }
            else { *out++ = 0xE0|(wc>>12); *out++ = 0x80|((wc>>6)&0x3F); *out++ = 0x80|(wc&0x3F); }
        }
        *out = 0; ctx->string_cache[index] = s;
    }
    return ctx->string_cache[index];
}

void arsc_free(arsc_ctx *ctx) {
    if (!ctx) return;
    for (uint32_t i = 0; i < ctx->string_count; i++) {
        free(ctx->patched_strings[i]);
        free(ctx->string_cache[i]);
    }
    for (int p = 0; p < ctx->package_count; p++) {
        for (int t = 0; t < ctx->packages[p].type_count; t++) {
            free((void*)ctx->packages[p].types[t].name);
        }
        for (int i = 0; i < ctx->packages[p].attr_entry_count; i++) {
            free(ctx->packages[p].attr_entries[i].name);
        }
    }
    free(ctx->patched); free(ctx->patched_strings); free(ctx->string_cache);
    free(ctx);
}
