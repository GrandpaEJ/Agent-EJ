#ifndef APK_ICON_H
#define APK_ICON_H

#include <stddef.h>
#include <stdint.h>

/* MT-style launcher icon replacement for an APK.
 *
 * The manifest's android:icon reference is resolved through resources.arsc to
 * every file path of that resource (all densities/configurations).  Raster
 * paths (.png/.webp) are listed or replaced; an adaptive-icon .xml is listed
 * with is_icon = 0 and is never rewritten.  android:roundIcon is not followed. */

typedef struct {
    char entry[256];   /* ZIP entry name, e.g. res/mipmap-hdpi-v4/ic_launcher.png */
    char config[64];   /* resource directory, e.g. mipmap-hdpi-v4 */
    int is_icon;       /* 1 when this entry is raster and replaceable */
} apk_icon_entry;

/* Lists candidate icon entries (from the manifest android:icon reference and
 * ARSC file paths) in a ZIP/APK. Returns count, fills up to max. Returns 0 when
 * the APK has no icon, -1 on bad arguments or an unreadable ZIP. */
int apk_icon_list(const char *apk_path, apk_icon_entry *out, int max);

/* Replaces every icon entry matching the manifest icon resource (or an explicit
 * entry when entry_override is non-empty) with the bytes of png_path.
 * Writes a new APK. key_path NULL or empty skips signing; with a key and a
 * NULL cert_path the existing pipeline uses its built-in certificate.  The
 * image bytes are written as-is (a PNG may replace a .webp entry and vice
 * versa; there is no transcoding).  Adaptive-icon XML entries are never
 * rewritten.
 * Returns 0 ok; counts replaced via *replaced.
 *   -1 bad arguments / unsafe entry / unreadable input / write failure
 *   -2 no replaceable raster icon (adaptive XML is unsupported)
 *   -3 input is not PNG or WebP, or the explicit entry is not raster
 *   -4 signing failed (the unsigned temporary APK is removed) */
#define APK_ICON_ERR_ARGS  (-1)
#define APK_ICON_ERR_NO_ICON (-2)
#define APK_ICON_ERR_IMAGE (-3)
#define APK_ICON_ERR_SIGN  (-4)

int apk_icon_replace(const char *apk_in, const char *png_path,
                     const char *entry_override, const char *apk_out,
                     const char *key_path, const char *cert_path, int *replaced);

/* Internal surface shared by format_apk_icon.c and format_apk_icon_arsc.c.
 * Define APK_ICON_INTERNAL before including this header to use it. */
#ifdef APK_ICON_INTERNAL
typedef struct {
    char path[256];
    char config[64];
} apk_icon_res_path;

/* Resolves res_id (0xPPTTEEEE) to every "res/..." file value of that resource
 * across configurations, following one level of reference aliases. */
int apk_icon_arsc_paths(const uint8_t *arsc, size_t size, uint32_t res_id,
                        apk_icon_res_path *out, int max);

/* Finds <application android:icon="..."> in binary AXML. On success returns 0
 * with *res_id set for a reference and/or type/name set for "@type/name".
 * Returns -1 when the manifest cannot be parsed or has no application icon. */
int apk_icon_manifest_icon(const uint8_t *axml, size_t size,
                           char *type, size_t type_cap,
                           char *name, size_t name_cap, uint32_t *res_id);

/* 1 for a .png or .webp entry name (case-insensitive). */
int apk_icon_is_raster(const char *entry);
#endif

#endif
