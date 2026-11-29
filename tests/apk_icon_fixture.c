/* Self-contained APK fixture builders for test_apk_icon.c. */
#include "apk_icon_fixture.h"
#include "formats.h"
#include <stdlib.h>
#include <string.h>

static void w16(uint8_t *p, size_t o, unsigned v) {
    p[o] = (uint8_t)v;
    p[o + 1] = (uint8_t)(v >> 8);
}
static void w32(uint8_t *p, size_t o, unsigned v) {
    p[o] = (uint8_t)v;
    p[o + 1] = (uint8_t)(v >> 8);
    p[o + 2] = (uint8_t)(v >> 16);
    p[o + 3] = (uint8_t)(v >> 24);
}

/* UTF-8 ResStringPool; returns the chunk size or 0. */
static size_t pool(uint8_t *b, size_t cap, const char *const *s, int n) {
    size_t hdr = 28, start = hdr + (size_t)n * 4, p = start;
    if (start > cap) return 0;
    for (int i = 0; i < n; i++) {
        size_t l = strlen(s[i]);
        if (l > 127 || p + l + 3 > cap) return 0;
        b[p++] = (uint8_t)l;                       /* UTF-16 length */
        b[p++] = (uint8_t)l;                       /* UTF-8 byte length */
        memcpy(b + p, s[i], l);
        p += l;
        b[p++] = 0;
    }
    size_t total = (p + 3) & ~(size_t)3;
    if (total > cap) return 0;
    memset(b + p, 0, total - p);
    w16(b, 0, 1); w16(b, 2, 28); w32(b, 4, (unsigned)total);
    w32(b, 8, (unsigned)n); w32(b, 12, 0); w32(b, 16, 0x100);
    w32(b, 20, (unsigned)start); w32(b, 24, 0);
    size_t off = 0;
    for (int i = 0; i < n; i++) {
        w32(b, hdr + (size_t)i * 4, (unsigned)off);
        off += strlen(s[i]) + 3;
    }
    return total;
}

static size_t start_elem(uint8_t *b, size_t cap, int name, int attr) {
    size_t n = attr ? 56 : 36;
    if (n > cap) return 0;
    memset(b, 0, n);
    w16(b, 0, 0x0102); w16(b, 2, 16); w32(b, 4, (unsigned)n);
    w32(b, 8, 1); w32(b, 12, 0xFFFFFFFFu); w32(b, 16, 0xFFFFFFFFu);
    w32(b, 20, (unsigned)name);
    w16(b, 24, 20); w16(b, 26, 20); w16(b, 28, attr ? 1 : 0);
    if (attr) {
        w32(b, 36, 0xFFFFFFFFu); w32(b, 40, 2); w32(b, 44, 3);
        w16(b, 48, 8); b[51] = 0x01; w32(b, 52, 0x7f020000u);
    }
    return n;
}

static size_t end_elem(uint8_t *b, size_t cap, int name) {
    if (cap < 24) return 0;
    memset(b, 0, 24);
    w16(b, 0, 0x0103); w16(b, 2, 16); w32(b, 4, 24);
    w32(b, 8, 1); w32(b, 12, 0xFFFFFFFFu);
    w32(b, 16, 0xFFFFFFFFu); w32(b, 20, (unsigned)name);
    return 24;
}

static size_t build_axml(uint8_t *b, size_t cap, int with_icon) {
    const char *s[4] = {"manifest", "application", "icon", "@mipmap/ic_launcher"};
    size_t off = 8, n = pool(b + off, cap - off, s, 4);
    if (!n) return 0;
    off += n;
    off += start_elem(b + off, cap - off, 0, 0);
    off += start_elem(b + off, cap - off, 1, with_icon);
    off += end_elem(b + off, cap - off, 1);
    off += end_elem(b + off, cap - off, 0);
    w32(b, 0, 0x00080003u); w32(b, 4, (unsigned)off);
    return off;
}

/* One-package resources.arsc with a mipmap/ic_launcher entry in three
 * configurations (mdpi, hdpi, anydpi). */
static size_t build_arsc(uint8_t *b, size_t cap) {
    static const char *g[3] = {
        "res/mipmap-mdpi/ic_launcher.png",
        "res/mipmap-hdpi/ic_launcher.png",
        "res/mipmap-anydpi-v26/ic_launcher.xml"
    };
    static const char *ts[1] = {"mipmap"}, *ks[1] = {"ic_launcher"};
    static const unsigned dens[3] = {160, 240, 0xFFFE};
    size_t off = 12, gp = pool(b + off, cap - off, g, 3);
    if (!gp) return 0;
    off += gp;
    size_t pkg = off, tp, kp;
    if (pkg + 288 > cap) return 0;
    memset(b + pkg, 0, 288);
    w16(b, pkg, 0x0200); w16(b, pkg + 2, 288);
    b[pkg + 8] = 0x7f;
    for (int i = 0; i < 4; i++) w16(b, pkg + 12 + (size_t)i * 2, "test"[i]);
    tp = pool(b + pkg + 288, cap - pkg - 288, ts, 1);
    if (!tp) return 0;
    kp = pool(b + pkg + 288 + tp, cap - pkg - 288 - tp, ks, 1);
    if (!kp) return 0;
    w32(b, pkg + 268, 288); w32(b, pkg + 276, (unsigned)(288 + tp));
    size_t q = 288 + tp + kp;
    if (pkg + q + 20 > cap) return 0;
    w16(b, pkg + q, 0x0202); w16(b, pkg + q + 2, 16); w32(b, pkg + q + 4, 20);
    b[pkg + q + 8] = 2; w32(b, pkg + q + 12, 1); w32(b, pkg + q + 16, 0);
    q += 20;
    for (int i = 0; i < 3; i++) {
        size_t hs = 84, cs = hs + 4 + 16;
        if (pkg + q + cs > cap) return 0;
        uint8_t *c = b + pkg + q;
        memset(c, 0, cs);
        w16(c, 0, 0x0201); w16(c, 2, (unsigned)hs); w32(c, 4, (unsigned)cs);
        c[8] = 2; w32(c, 12, 1); w32(c, 16, (unsigned)(hs + 4));
        w32(c, 20, 64); w16(c, 20 + 14, dens[i]);
        w32(c, hs, 0);
        uint8_t *e = c + hs + 4;
        w16(e, 0, 8); w32(e, 4, 0); w32(e, 8, 8); e[11] = 0x03;
        w32(e, 12, (unsigned)i);
        q += cs;
    }
    w32(b, pkg + 4, (unsigned)q);
    w32(b, 0, 0x0002); w16(b, 2, 12); w32(b, 4, (unsigned)(pkg + q)); w32(b, 8, 1);
    return pkg + q;
}

const uint8_t apk_icon_test_old_png[APK_ICON_TEST_OLD_PNG_LEN] = {
    0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3, 4, 5, 6, 7, 8
};
const uint8_t apk_icon_test_new_png[APK_ICON_TEST_NEW_PNG_LEN] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
    0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x60, 0x60, 0xf8, 0xff,
    0x1f, 0x00, 0x03, 0x02, 0x01, 0xff, 0xe6, 0x77, 0x0b, 0xae, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
};
const uint8_t apk_icon_test_webp[APK_ICON_TEST_WEBP_LEN] = {
    'R', 'I', 'F', 'F', 8, 0, 0, 0, 'W', 'E', 'B', 'P', 1, 2, 3, 4
};

int apk_icon_test_make_apk(const char *path, int with_icon) {
    uint8_t m[1024], a[2048];
    size_t msz = build_axml(m, sizeof(m), with_icon);
    size_t asz = build_arsc(a, sizeof(a));
    if (!msz || !asz) return -1;
    zip_writer *z = zip_writer_open(path);
    if (!z) return -1;
    int rc = 0;
    rc |= zip_writer_add(z, "AndroidManifest.xml", m, msz, 1, 0);
    rc |= zip_writer_add(z, "resources.arsc", a, asz, 0, 4);
    rc |= zip_writer_add(z, "res/mipmap-mdpi/ic_launcher.png",
                         apk_icon_test_old_png, APK_ICON_TEST_OLD_PNG_LEN, 0, 4);
    rc |= zip_writer_add(z, "res/mipmap-hdpi/ic_launcher.png",
                         apk_icon_test_old_png, APK_ICON_TEST_OLD_PNG_LEN, 0, 4);
    rc |= zip_writer_add(z, "res/mipmap-anydpi-v26/ic_launcher.xml", "xml", 3, 0, 0);
    rc |= zip_writer_add(z, "res/mipmap-mdpi/pic.webp",
                         apk_icon_test_webp, APK_ICON_TEST_WEBP_LEN, 0, 0);
    rc |= zip_writer_add(z, "classes.dex", "dex\n035", 7, 0, 0);
    rc |= zip_writer_add(z, "META-INF/CERT.SF", "sig", 3, 0, 0);
    if (zip_writer_close(z) != 0) rc = -1;
    return rc;
}
