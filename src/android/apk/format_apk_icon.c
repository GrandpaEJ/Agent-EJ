/* Orchestration for MT-style APK icon replacement: resolve the manifest icon
 * through ARSC, list matching ZIP entries, then copy the APK replacing the
 * raster icons and optionally run the existing signing pipeline. */
#define APK_ICON_INTERNAL
#include "apk_icon.h"
#include "formats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    apk_icon_res_path paths[128];
    int np;
    char type[64];
    char name[192];
    uint32_t rid;
    int literal;
} icon_info;

static int is_sig(const char *n) {
    if (strncasecmp(n, "META-INF/", 9) != 0 || strchr(n + 9, '/')) return 0;
    const char *b = n + 9;
    size_t l = strlen(b);
    if (l == 11 && strncasecmp(b, "MANIFEST.MF", 11) == 0) return 1;
    if (l >= 3 && (strncasecmp(b + l - 3, ".SF", 3) == 0 ||
                   strncasecmp(b + l - 3, ".EC", 3) == 0)) return 1;
    if (l >= 4 && (strncasecmp(b + l - 4, ".DSA", 4) == 0 ||
                   strncasecmp(b + l - 4, ".RSA", 4) == 0)) return 1;
    return l > 4 && strncasecmp(b, "SIG-", 4) == 0 && strchr(b, '.') != NULL;
}

/* Rejects absolute paths, backslashes, empty/. /.. segments and overlong
 * names before a name is used as a replacement target. */
static int safe_entry(const char *n) {
    if (!n || !n[0] || strlen(n) >= 256 || n[0] == '/' || strchr(n, '\\')) return 0;
    for (const char *p = n; *p;) {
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
    if (strncmp(path, "res/", 4) != 0) return;
    const char *s = path + 4, *e = strchr(s, '/');
    if (!e) return;
    size_t n = (size_t)(e - s);
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

static int find_index(zip_archive *za, const char *name) {
    int n = zip_get_num_entries(za);
    for (int i = 0; i < n; i++) {
        const char *e = zip_get_entry_name(za, i);
        if (e && strcmp(e, name) == 0) return i;
    }
    return -1;
}

static uint8_t *entry_bytes(zip_archive *za, const char *name, size_t *sz) {
    int i = find_index(za, name);
    return i >= 0 ? zip_extract_entry(za, i, sz) : NULL;
}

/* Character-level literal value match, used when ARSC gives no file values. */
static int pattern_match(const char *en, const char *type, const char *name) {
    if (strncmp(en, "res/", 4) != 0) return 0;
    const char *d = en + 4, *slash = strchr(d, '/');
    if (!slash) return 0;
    size_t dl = (size_t)(slash - d), tl = strlen(type), nl = strlen(name);
    int ok = (dl == tl && strncmp(d, type, tl) == 0) ||
             (dl > tl && strncmp(d, type, tl) == 0 && d[tl] == '-');
    const char *f = slash + 1, *dot = strrchr(f, '.');
    if (!ok || !dot || dot == f || (size_t)(dot - f) != nl) return 0;
    return strncmp(f, name, nl) == 0 && apk_icon_is_raster(en);
}

static int load_info(zip_archive *za, icon_info *in) {
    memset(in, 0, sizeof(*in));
    size_t msz = 0;
    uint8_t *m = entry_bytes(za, "AndroidManifest.xml", &msz);
    if (!m) return 0;
    char type[64], name[192];
    int got = apk_icon_manifest_icon(m, msz, type, sizeof(type), name, sizeof(name), &in->rid);
    free(m);
    if (got != 0) return 0;
    snprintf(in->type, sizeof(in->type), "%s", type);
    snprintf(in->name, sizeof(in->name), "%s", name);
    if (!in->rid && !type[0] && name[0]) {
        in->literal = 1;
        return 1;
    }

    size_t asz = 0;
    uint8_t *a = entry_bytes(za, "resources.arsc", &asz);
    if (a) {
        if (in->rid) in->np = apk_icon_arsc_paths(a, asz, in->rid, in->paths, 128);
        if (!in->np && in->rid && (!type[0] || !name[0])) {
            arsc_ctx *ac = arsc_parse(a, asz);
            if (ac) {
                const char *r = arsc_lookup_id(ac, in->rid);
                const char *slash = r ? strchr(r, '/') : NULL;
                if (slash) {
                    size_t tl = (size_t)(slash - r);
                    if (tl >= sizeof(type)) tl = sizeof(type) - 1;
                    memcpy(type, r, tl);
                    type[tl] = '\0';
                    snprintf(name, sizeof(name), "%s", slash + 1);
                }
                arsc_free(ac);
            }
        }
        if (!in->np && !in->rid && type[0] && name[0]) {
            arsc_ctx *ac = arsc_parse(a, asz);
            if (ac) {
                in->rid = arsc_reverse_lookup(ac, type, name);
                if (in->rid != 0xFFFFFFFFu)
                    in->np = apk_icon_arsc_paths(a, asz, in->rid, in->paths, 128);
                else
                    in->rid = 0;
                arsc_free(ac);
            }
        }
        free(a);
    }
    snprintf(in->type, sizeof(in->type), "%s", type);
    snprintf(in->name, sizeof(in->name), "%s", name);
    return 1;
}

static int discover(zip_archive *za, apk_icon_entry *out, int max) {
    if (max <= 0) return 0;
    icon_info in;
    if (!load_info(za, &in)) return 0;
    int n = 0, total = zip_get_num_entries(za);
    for (int i = 0; i < total && n < max; i++) {
        const char *en = zip_get_entry_name(za, i);
        if (!en || !safe_entry(en) || is_sig(en)) continue;
        int pi = -1;
        if (in.literal) {
            if (strcmp(en, in.name) != 0) continue;
        } else {
            for (int p = 0; p < in.np; p++)
                if (strcmp(en, in.paths[p].path) == 0) { pi = p; break; }
            if (pi < 0) {
                if (in.np > 0 || !in.type[0] || !in.name[0] ||
                    !pattern_match(en, in.type, in.name)) continue;
            }
        }
        snprintf(out[n].entry, sizeof(out[n].entry), "%s", en);
        if (pi >= 0) snprintf(out[n].config, sizeof(out[n].config), "%s", in.paths[pi].config);
        else config_of(en, out[n].config, sizeof(out[n].config));
        out[n].is_icon = apk_icon_is_raster(en);
        n++;
    }
    return n;
}

int apk_icon_list(const char *apk_path, apk_icon_entry *out, int max) {
    if (!apk_path || !apk_path[0] || !out || max <= 0) return -1;
    zip_archive *za = zip_open(apk_path);
    if (!za) return -1;
    int n = discover(za, out, max);
    zip_close(za);
    return n;
}

static int image_ok(const uint8_t *d, size_t n) {
    static const uint8_t png[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n >= sizeof(png) && memcmp(d, png, sizeof(png)) == 0) return 1;
    return n >= 12 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WEBP", 4) == 0;
}

static uint8_t *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n <= 0 || n > 64L * 1024 * 1024) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *b = malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) *len = (size_t)n;
    return b;
}

static int name_in(const char *const *names, int n, const char *name) {
    for (int i = 0; i < n; i++) if (strcmp(names[i], name) == 0) return 1;
    return 0;
}

int apk_icon_replace(const char *apk_in, const char *png_path,
                     const char *entry_override, const char *apk_out,
                     const char *key_path, const char *cert_path, int *replaced) {
    if (replaced) *replaced = 0;
    if (!apk_in || !apk_in[0] || !png_path || !png_path[0] ||
        !apk_out || !apk_out[0]) return APK_ICON_ERR_ARGS;

    size_t imgsz = 0;
    uint8_t *img = read_file(png_path, &imgsz);
    if (!img) return APK_ICON_ERR_ARGS;
    if (!image_ok(img, imgsz)) { free(img); return APK_ICON_ERR_IMAGE; }

    zip_archive *za = zip_open(apk_in);
    if (!za) { free(img); return APK_ICON_ERR_ARGS; }

    const char *sel[256];
    int nsel = 0;
    apk_icon_entry *meta = NULL;
    if (entry_override && entry_override[0]) {
        if (!safe_entry(entry_override)) {
            zip_close(za); free(img); return APK_ICON_ERR_ARGS;
        }
        if (is_sig(entry_override) || !apk_icon_is_raster(entry_override)) {
            zip_close(za); free(img); return APK_ICON_ERR_IMAGE;
        }
        if (find_index(za, entry_override) < 0) {
            zip_close(za); free(img); return APK_ICON_ERR_NO_ICON;
        }
        sel[nsel++] = entry_override;
    } else {
        meta = calloc(256, sizeof(*meta));
        if (!meta) { zip_close(za); free(img); return APK_ICON_ERR_ARGS; }
        int n = discover(za, meta, 256);
        for (int i = 0; i < n && nsel < 256; i++)
            if (meta[i].is_icon) sel[nsel++] = meta[i].entry;
        if (!nsel) {
            free(meta); zip_close(za); free(img); return APK_ICON_ERR_NO_ICON;
        }
    }

    char tmp[4096];
    int tl = snprintf(tmp, sizeof(tmp), "%s.icon.zip", apk_out);
    if (tl < 0 || (size_t)tl >= sizeof(tmp)) {
        free(meta); zip_close(za); free(img);
        return APK_ICON_ERR_ARGS;
    }
    zip_writer *zw = zip_writer_open(tmp);
    if (!zw) { free(meta); zip_close(za); free(img); return APK_ICON_ERR_ARGS; }

    int rc = 0, done = 0, total = zip_get_num_entries(za);
    for (int i = 0; i < total && rc == 0; i++) {
        const char *en = zip_get_entry_name(za, i);
        if (!en) continue;
        size_t l = strlen(en);
        if (!l || en[l - 1] == '/' || is_sig(en)) continue;
        if (name_in(sel, nsel, en)) {
            rc = zip_writer_add(zw, en, img, imgsz,
                                zip_entry_is_compressed(za, i), 4) == 0 ? 0 : -1;
            if (rc == 0) done++;
        } else {
            rc = zip_copy_entry(zw, za, i, 4) == 0 ? 0 : -1;
        }
    }
    int wrc = zip_writer_close(zw);
    zip_close(za);
    free(meta);
    free(img);
    if (rc != 0 || wrc != 0) { remove(tmp); return APK_ICON_ERR_ARGS; }
    if (!done) { remove(tmp); return APK_ICON_ERR_NO_ICON; }

    if (key_path && key_path[0]) {
        if (apk_sign_pipeline(tmp, apk_out, key_path, cert_path) != 0) {
            remove(tmp);
            return APK_ICON_ERR_SIGN;
        }
    } else if (rename(tmp, apk_out) != 0) {
        remove(tmp);
        return APK_ICON_ERR_ARGS;
    }
    if (replaced) *replaced = done;
    return 0;
}
