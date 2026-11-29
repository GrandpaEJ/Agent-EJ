/* Binary-manifest icon lookup and raster-name test for APK icon replacement. */
#define APK_ICON_INTERNAL
#include "apk_icon.h"
#include "formats.h"
#include "../axml/format_axml_internal.h"
#include "../axml/format_axml_enum.h"
#include <stdlib.h>
#include <string.h>

static const char *astr(axml_ctx *c, int i) {
    return (i >= 0 && i < c->pool.count) ? c->pool.strings[i] : NULL;
}

static void copy_bounded(char *dst, size_t cap, const char *src, size_t n) {
    if (!cap) return;
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* Splits "@mipmap/ic" or "@7f020000"; a plain value is kept as a literal. */
static void parse_icon_value(const char *v, char *type, size_t tc,
                             char *name, size_t nc, uint32_t *id) {
    type[0] = name[0] = '\0';
    if (!v) return;
    while (*v == ' ' || *v == '\t') v++;
    if (*v != '@') { copy_bounded(name, nc, v, strlen(v)); return; }
    v++;
    if (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) {
        char *end = NULL;
        unsigned long x = strtoul(v + 2, &end, 16);
        if (end && end != v + 2) *id = (uint32_t)x;
        return;
    }
    const char *slash = strchr(v, '/');
    if (slash && slash > v) {
        copy_bounded(type, tc, v, (size_t)(slash - v));
        copy_bounded(name, nc, slash + 1, strlen(slash + 1));
        return;
    }
    int hex = *v != '\0';
    for (const char *p = v; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') ||
              (*p >= 'A' && *p <= 'F'))) hex = 0;
    if (hex) {
        char *end = NULL;
        unsigned long x = strtoul(v, &end, 16);
        if (end && end != v) *id = (uint32_t)x;
    }
}

int apk_icon_manifest_icon(const uint8_t *axml, size_t size,
                           char *type, size_t type_cap,
                           char *name, size_t name_cap, uint32_t *res_id) {
    if (!axml || !res_id) return -1;
    char tbuf[64], nbuf[192];
    if (!type || type_cap == 0) { type = tbuf; type_cap = sizeof(tbuf); }
    if (!name || name_cap == 0) { name = nbuf; name_cap = sizeof(nbuf); }
    type[0] = '\0';
    name[0] = '\0';
    *res_id = 0;
    axml_ctx *c = axml_parse(axml, size);
    if (!c) return -1;
    int depth = 0, found = 0;
    for (int i = 0; i < c->event_count && !found; i++) {
        if (c->event_types[i] == 3) {
            if (depth > 0) depth--;
            continue;
        }
        if (c->event_types[i] != 2) continue;
        depth++;
        const char *en = astr(c, c->event_name[i]);
        if (depth != 2 || !en || strcmp(en, "application") != 0) continue;
        axml_element *e = &c->elements[i];
        for (int a = 0; a < e->attr_count && !found; a++) {
            const char *an = astr(c, e->attr_name[a]);
            const char *ans = astr(c, e->attr_ns[a]);
            if (!an || strcmp(an, "icon") != 0) continue;
            if (ans && ans[0] && strcmp(ans, AXML_ANDROID_NS) != 0) continue;
            if (e->attr_type[a] == 0x01 && e->attr_data[a]) *res_id = e->attr_data[a];
            const char *v = NULL;
            if (e->attr_raw[a] >= 0) v = astr(c, e->attr_raw[a]);
            else if (e->attr_type[a] == 0x03) v = astr(c, (int)e->attr_data[a]);
            parse_icon_value(v, type, type_cap, name, name_cap, res_id);
            found = 1;
        }
    }
    axml_free(c);
    return found ? 0 : -1;
}

int apk_icon_is_raster(const char *entry) {
    if (!entry) return 0;
    size_t n = strlen(entry);
    if (n > 4 && entry[n - 4] == '.' &&
        (entry[n - 3] == 'p' || entry[n - 3] == 'P') &&
        (entry[n - 2] == 'n' || entry[n - 2] == 'N') &&
        (entry[n - 1] == 'g' || entry[n - 1] == 'G')) return 1;
    if (n > 5 && entry[n - 5] == '.' &&
        (entry[n - 4] == 'w' || entry[n - 4] == 'W') &&
        (entry[n - 3] == 'e' || entry[n - 3] == 'E') &&
        (entry[n - 2] == 'b' || entry[n - 2] == 'B') &&
        (entry[n - 1] == 'p' || entry[n - 1] == 'P')) return 1;
    return 0;
}
