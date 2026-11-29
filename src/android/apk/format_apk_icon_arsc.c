/* resources.arsc file-path resolution for APK icon replacement.  The table
 * walk is read-only and bounds checked on every offset; it understands normal,
 * sparse (flag 0x01) and 16-bit-offset (flag 0x02) type chunks and compact
 * entries (flag 0x0008). */
#define APK_ICON_INTERNAL
#include "apk_icon.h"
#include "formats.h"
#include <stdio.h>
#include <string.h>

#define RES_STRING_POOL   0x0001
#define RES_TABLE_PACKAGE 0x0200
#define RES_TABLE_TYPE    0x0201
#define ENTRY_COMPACT     0x0008
#define TYPE_SPARSE       0x01
#define TYPE_OFFSET16     0x02

static uint16_t r16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t r32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Copies string idx of a ResStringPool into out (UTF-16 is transcoded). */
static int pool_str(const uint8_t *p, size_t sz, uint32_t idx, char *out, size_t cap) {
    if (!p || sz < 28 || cap == 0) return -1;
    uint16_t hdr = r16(p + 2);
    uint32_t cnt = r32(p + 8), flags = r32(p + 16), start = r32(p + 20);
    if (hdr < 28 || hdr > sz || start > sz || idx >= cnt) return -1;
    if ((uint64_t)hdr + (uint64_t)idx * 4u + 4u > sz) return -1;
    uint64_t pos = (uint64_t)start + r32(p + hdr + (size_t)idx * 4u);
    if (pos >= sz) return -1;
    if (flags & (1u << 8)) {                       /* UTF-8 */
        pos += (p[pos] & 0x80) ? 2u : 1u;
        if (pos >= sz) return -1;
        uint32_t n;
        if (p[pos] & 0x80) {
            if (pos + 2 > sz) return -1;
            n = ((uint32_t)(p[pos] & 0x7F) << 8) | p[pos + 1];
            pos += 2;
        } else {
            n = p[pos++];
        }
        if (pos + n > sz) n = (uint32_t)(sz - pos);
        if (n >= cap) n = (uint32_t)cap - 1;
        memcpy(out, p + pos, n);
        out[n] = '\0';
        return 0;
    }
    uint32_t n = r16(p + pos);                     /* UTF-16 */
    pos += 2;
    if (n & 0x8000) {
        if (pos + 2 > sz) return -1;
        n = ((n & 0x7FFFu) << 16) | r16(p + pos);
        pos += 2;
    }
    size_t o = 0;
    for (uint32_t i = 0; i < n && pos + 2 <= sz && o + 1 < cap; i++, pos += 2) {
        uint16_t wc = r16(p + pos);
        if (wc < 0x80) out[o++] = (char)wc;
        else if (wc < 0x800 && o + 2 < cap) {
            out[o++] = (char)(0xC0 | (wc >> 6));
            out[o++] = (char)(0x80 | (wc & 0x3F));
        } else if (o + 3 < cap) {
            out[o++] = (char)(0xE0 | (wc >> 12));
            out[o++] = (char)(0x80 | ((wc >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (wc & 0x3F));
        }
    }
    out[o] = '\0';
    return 0;
}

/* Only real resource files below res/ are accepted. */
static int path_ok(const char *s) {
    size_t n = strlen(s);
    if (strncmp(s, "res/", 4) != 0 || n < 6 || n >= 256) return 0;
    for (const char *p = s; *p;) {
        const char *e = strchr(p, '/');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == 0 || (l == 1 && p[0] == '.') ||
            (l == 2 && p[0] == '.' && p[1] == '.')) return 0;
        if (!e) break;
        p = e + 1;
    }
    return 1;
}

static void config_of(const char *path, char *out, size_t cap) {
    out[0] = '\0';
    const char *s = path + 4, *e = strchr(s, '/');
    if (!e) return;
    size_t n = (size_t)(e - s);
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

static void add_path(apk_icon_res_path *out, int max, int *count, const char *path) {
    for (int i = 0; i < *count; i++)
        if (strcmp(out[i].path, path) == 0) return;
    if (*count >= max) return;
    snprintf(out[*count].path, sizeof(out[*count].path), "%s", path);
    config_of(path, out[*count].config, sizeof(out[*count].config));
    (*count)++;
}

/* Returns the entry record at entry index idx, or NULL when absent/broken. */
static const uint8_t *type_entry(const uint8_t *c, uint32_t cs, uint32_t idx) {
    if (cs < 20) return NULL;
    uint16_t hdr = r16(c + 2);
    uint8_t fl = c[9];
    uint32_t cnt = r32(c + 12), start = r32(c + 16);
    if (hdr < 20 || hdr > cs || start > cs) return NULL;
    const uint8_t *off = c + hdr;
    uint64_t eo = 0;
    if (fl & TYPE_SPARSE) {
        if ((uint64_t)cnt * 4u > (uint64_t)cs - hdr) return NULL;
        int found = 0;
        for (uint32_t i = 0; i < cnt; i++) {
            if (r16(off + (size_t)i * 4) == idx) {
                eo = (uint64_t)r16(off + (size_t)i * 4 + 2) * 4u;
                found = 1;
                break;
            }
        }
        if (!found) return NULL;
    } else if (fl & TYPE_OFFSET16) {
        if (idx >= cnt || (uint64_t)hdr + (uint64_t)(idx + 1) * 2u > cs) return NULL;
        uint16_t o = r16(off + (size_t)idx * 2);
        if (o == 0xFFFFu) return NULL;
        eo = (uint64_t)o * 4u;
    } else {
        if (idx >= cnt || (uint64_t)hdr + (uint64_t)(idx + 1) * 4u > cs) return NULL;
        uint32_t o = r32(off + (size_t)idx * 4);
        if (o == 0xFFFFFFFFu) return NULL;
        eo = o;
    }
    if (eo + 4u > (uint64_t)cs - start) return NULL;
    return c + start + eo;
}

static int entry_value(const uint8_t *e, const uint8_t *end, uint8_t *dt, uint32_t *v) {
    size_t avail = (size_t)(end - e);
    if (avail < 4) return -1;
    uint16_t fl = r16(e + 2);
    if (fl & ENTRY_COMPACT) {
        if (avail < 8) return -1;
        *dt = (uint8_t)(fl >> 8);
        *v = r32(e + 4);
        return 0;
    }
    uint16_t es = r16(e);
    if (es < 8 || (size_t)es + 8 > avail) return -1;
    const uint8_t *rv = e + es;
    if (r16(rv) < 8) return -1;
    *dt = rv[3];
    *v = r32(rv + 4);
    return 0;
}

static int resolve_id(const uint8_t *data, size_t size, uint32_t id, int depth,
                      uint32_t *seen, int nseen, apk_icon_res_path *out,
                      int max, int *count) {
    if (!id || depth > 6 || nseen >= 8) return 0;
    for (int i = 0; i < nseen; i++) if (seen[i] == id) return 0;
    seen[nseen++] = id;
    if (size < 12) return 0;
    uint32_t hdr = r16(data + 2), total = r32(data + 4);
    if (hdr < 12 || hdr > total || total > size) return 0;

    const uint8_t *gp = NULL;
    size_t gps = 0;
    for (uint64_t off = hdr; off + 8 <= total;) {
        uint16_t t = r16(data + off);
        uint32_t cs = r32(data + off + 4);
        if (cs < 8 || cs > total - off) break;
        if (t == RES_STRING_POOL && !gp) { gp = data + off; gps = cs; }
        off += cs;
    }
    if (!gp) return 0;

    uint8_t pkg_id = (uint8_t)(id >> 24), tid = (uint8_t)(id >> 16);
    uint32_t eidx = id & 0xFFFF;
    for (uint64_t off = hdr; off + 8 <= total;) {
        uint16_t t = r16(data + off);
        uint32_t cs = r32(data + off + 4);
        if (cs < 8 || cs > total - off) break;
        uint16_t ph = r16(data + off + 2);
        if (t != RES_TABLE_PACKAGE || cs < 12 || ph < 8 || ph > cs ||
            data[off + 8] != pkg_id) {
            off += cs;
            continue;
        }
        uint64_t pend = off + cs;
        for (uint64_t po = off + ph; po + 8 <= pend;) {
            uint16_t pt = r16(data + po);
            uint32_t pcs = r32(data + po + 4);
            if (pcs < 12 || pcs > pend - po) break;
            if (pt == RES_TABLE_TYPE && pcs >= 20 && data[po + 8] == tid) {
                const uint8_t *e = type_entry(data + po, pcs, eidx);
                uint8_t dt;
                uint32_t v;
                if (e && entry_value(e, data + po + pcs, &dt, &v) == 0) {
                    if (dt == 0x03) {
                        char path[256];
                        if (pool_str(gp, gps, v, path, sizeof(path)) == 0 && path_ok(path))
                            add_path(out, max, count, path);
                    } else if (dt == 0x01) {
                        resolve_id(data, size, v, depth + 1, seen, nseen, out, max, count);
                    }
                }
            }
            po += pcs;
        }
        off += cs;
    }
    return 0;
}

int apk_icon_arsc_paths(const uint8_t *arsc, size_t size, uint32_t res_id,
                        apk_icon_res_path *out, int max) {
    if (!arsc || !out || max <= 0) return 0;
    int count = 0;
    uint32_t seen[8];
    resolve_id(arsc, size, res_id, 0, seen, 0, out, max, &count);
    return count;
}
