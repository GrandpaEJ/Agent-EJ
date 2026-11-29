/* Unit tests for native APK icon discovery/replacement.
 * A self-contained APK fixture is built in memory (binary AXML + ARSC + ZIP),
 * so the core paths run without the Android SDK.  An optional real APK path
 * exercises the same API against aapt2-authored resources.arsc. */
#define APK_ICON_INTERNAL
#include "apk_icon.h"
#include "formats.h"
#include "apk_icon_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

#define CHECK(c, m) do { \
    if (c) printf("ok - %s\n", m); \
    else { printf("FAIL - %s (line %d)\n", m, __LINE__); failures++; } \
} while (0)

static int find_entry(zip_archive *z, const char *name) {
    for (int i = 0; i < zip_get_num_entries(z); i++) {
        const char *n = zip_get_entry_name(z, i);
        if (n && strcmp(n, name) == 0) return i;
    }
    return -1;
}

static int entry_is(const char *apk, const char *name, const uint8_t *want, size_t n) {
    zip_archive *z = zip_open(apk);
    if (!z) return 0;
    int i = find_entry(z, name);
    size_t sz = 0;
    void *d = i >= 0 ? zip_extract_entry(z, i, &sz) : NULL;
    int ok = d && sz == n && memcmp(d, want, n) == 0;
    free(d);
    zip_close(z);
    return ok;
}

static int entry_missing(const char *apk, const char *name) {
    zip_archive *z = zip_open(apk);
    if (!z) return 0;
    int ok = find_entry(z, name) < 0;
    zip_close(z);
    return ok;
}

static void test_fixture(const char *work) {
    char apk[1024], out[1024], bad[1024], slip[1024];
    snprintf(apk, sizeof(apk), "%s/fixture.apk", work);
    snprintf(out, sizeof(out), "%s/out.apk", work);
    snprintf(bad, sizeof(bad), "%s/bad.png", work);
    snprintf(slip, sizeof(slip), "%s/slip.apk", work);
    remove(out); remove(slip); remove(bad);
    CHECK(apk_icon_test_make_apk(apk, 1) == 0, "build self-contained APK fixture");

    apk_icon_entry e[16];
    int n = apk_icon_list(apk, e, 16);
    CHECK(n == 3, "list finds mdpi/hdpi png plus adaptive xml");
    int png = 0, xml = 0;
    for (int i = 0; i < n; i++) {
        if (strcmp(e[i].entry, "res/mipmap-anydpi-v26/ic_launcher.xml") == 0) xml = !e[i].is_icon;
        else if (strstr(e[i].entry, "ic_launcher.png")) png += e[i].is_icon;
    }
    CHECK(png == 2 && xml == 1, "raster entries are replaceable, XML is not");

    int replaced = 0;
    FILE *f = fopen(bad, "wb");
    if (f) { fwrite("not an image", 1, 12, f); fclose(f); }
    int rc = apk_icon_replace(apk, bad, NULL, out, NULL, NULL, &replaced);
    CHECK(rc == APK_ICON_ERR_IMAGE, "non-image input is rejected");
    CHECK(access(out, F_OK) != 0, "rejected replacement leaves no output");

    f = fopen(bad, "wb");
    if (f) { fwrite(apk_icon_test_new_png, 1, APK_ICON_TEST_NEW_PNG_LEN, f); fclose(f); }
    rc = apk_icon_replace(apk, bad, NULL, out, NULL, NULL, &replaced);
    CHECK(rc == 0 && replaced == 2, "replace rewrites both raster icons");
    CHECK(entry_is(out, "res/mipmap-mdpi/ic_launcher.png", apk_icon_test_new_png, APK_ICON_TEST_NEW_PNG_LEN),
          "mdpi icon carries the new bytes");
    CHECK(entry_is(out, "res/mipmap-hdpi/ic_launcher.png", apk_icon_test_new_png, APK_ICON_TEST_NEW_PNG_LEN),
          "hdpi icon carries the new bytes");
    CHECK(entry_is(out, "res/mipmap-anydpi-v26/ic_launcher.xml", (const uint8_t *)"xml", 3),
          "adaptive XML is untouched");
    CHECK(entry_is(out, "classes.dex", (const uint8_t *)"dex\n035", 7),
          "unrelated entries are preserved");
    CHECK(entry_missing(out, "META-INF/CERT.SF"), "old signature files are dropped");
    CHECK(apk_icon_list(out, e, 16) == 3, "replacement output still lists the icons");

    rc = apk_icon_replace(apk, bad, "res/mipmap-hdpi/ic_launcher.png", out, NULL, NULL, &replaced);
    CHECK(rc == 0 && replaced == 1, "explicit entry replaces exactly one icon");
    CHECK(entry_is(out, "res/mipmap-mdpi/ic_launcher.png", apk_icon_test_old_png, APK_ICON_TEST_OLD_PNG_LEN),
          "non-selected icon keeps its bytes");

    rc = apk_icon_replace(apk, bad, "../evil.png", slip, NULL, NULL, &replaced);
    CHECK(rc != 0 && access(slip, F_OK) != 0, "zip-slip entry override is rejected");

    rc = apk_icon_replace(apk, bad, "res/mipmap-anydpi-v26/ic_launcher.xml", out, NULL, NULL, &replaced);
    CHECK(rc == APK_ICON_ERR_IMAGE, "adaptive XML cannot be used as an override");

    f = fopen(bad, "wb");
    if (f) { fwrite(apk_icon_test_webp, 1, APK_ICON_TEST_WEBP_LEN, f); fclose(f); }
    rc = apk_icon_replace(apk, bad, "res/mipmap-mdpi/pic.webp", out, NULL, NULL, &replaced);
    CHECK(rc == 0 && replaced == 1, "WebP input and explicit .webp entry work");

    remove(out);
    rc = apk_icon_replace(apk, bad, NULL, out, "missing-key.pem", NULL, &replaced);
    CHECK(rc == APK_ICON_ERR_SIGN, "signing failure is reported without an output");
    CHECK(access(out, F_OK) != 0, "signing failure leaves no output");

    char none[1024];
    snprintf(none, sizeof(none), "%s/noicon.apk", work);
    CHECK(apk_icon_test_make_apk(none, 0) == 0, "build APK without android:icon");
    CHECK(apk_icon_list(none, e, 16) == 0, "no icon yields an empty list");
    rc = apk_icon_replace(none, bad, NULL, out, NULL, NULL, &replaced);
    CHECK(rc == APK_ICON_ERR_NO_ICON, "no icon replacement is rejected");

    CHECK(apk_icon_list("/nonexistent/x.apk", e, 16) < 0, "unreadable APK is an error");
}

static void test_real_apk(const char *apk, const char *work) {
    apk_icon_entry e[64];
    int n = apk_icon_list(apk, e, 64);
    printf("# real APK %s: %d icon entries\n", apk, n);
    CHECK(n >= 0, "real APK manifest/ARSC can be parsed");
    int raster = 0;
    for (int i = 0; i < n; i++) if (e[i].is_icon) raster++;
    printf("# real APK raster entries: %d\n", raster);
    char png[1024], out[1024];
    snprintf(png, sizeof(png), "%s/real.png", work);
    snprintf(out, sizeof(out), "%s/real-out.apk", work);
    remove(out);
    FILE *f = fopen(png, "wb");
    if (f) { fwrite(apk_icon_test_new_png, 1, APK_ICON_TEST_NEW_PNG_LEN, f); fclose(f); }
    int replaced = 0;
    if (!raster) {
        int rc = apk_icon_replace(apk, png, NULL, out, NULL, NULL, &replaced);
        CHECK(rc == APK_ICON_ERR_NO_ICON, "adaptive-only APK has no raster replacement");
        return;
    }
    int rc = apk_icon_replace(apk, png, NULL, out, NULL, NULL, &replaced);
    CHECK(rc == 0 && replaced == raster, "real APK raster icons replaced");
    zip_archive *z = zip_open(out);
    CHECK(z != NULL, "real APK output opens as a ZIP");
    zip_close(z);
}

/* The real pipeline is covered by test_apk_signing.sh; here signing is only
 * checked for error propagation. */
int apk_sign_pipeline(const char *in_zip, const char *out_apk,
                      const char *key_path, const char *cert_path) {
    (void)in_zip; (void)out_apk; (void)key_path; (void)cert_path;
    return -1;
}

static void test_corrupt_inputs(void) {
    uint8_t b[512];
    unsigned x = 1;
    for (int n = 0; n <= (int)sizeof(b); n++) {
        for (int i = 0; i < n; i++) {
            x = x * 1103515245u + 12345u;
            b[i] = (uint8_t)(x >> 16);
        }
        apk_icon_res_path p[4];
        char t[32], name[32];
        uint32_t id = 0;
        apk_icon_arsc_paths(b, (size_t)n, 0x7f020000u, p, 4);
        apk_icon_manifest_icon(b, (size_t)n, t, sizeof(t), name, sizeof(name), &id);
    }
    CHECK(1, "corrupt ARSC/AXML buffers are handled without crashing");
}

static void test_arsc_mutations(const char *apk) {
    zip_archive *z = zip_open(apk);
    if (!z) return;
    int i = find_entry(z, "resources.arsc");
    size_t n = 0;
    uint8_t *b = i >= 0 ? zip_extract_entry(z, i, &n) : NULL;
    zip_close(z);
    if (!b) return;
    for (size_t off = 0; off < n; off += 7) {
        uint8_t save = b[off];
        b[off] = (uint8_t)(save ^ 0x5A);
        apk_icon_res_path p[8];
        apk_icon_arsc_paths(b, n, 0x7f020000u, p, 8);
        b[off] = save;
    }
    free(b);
    CHECK(1, "mutated real ARSC entries are handled without crashing");
}

int main(int argc, char **argv) {
    const char *work = argc > 1 ? argv[1] : "/tmp/opencode/apkicon-work";
    test_fixture(work);
    test_corrupt_inputs();
    char apk[1024];
    snprintf(apk, sizeof(apk), "%s/fixture.apk", work);
    test_arsc_mutations(apk);
    if (argc > 2 && argv[2][0]) test_real_apk(argv[2], work);
    printf("== apk icon tests: %s ==\n", failures ? "FAIL" : "pass");
    return failures ? 1 : 0;
}
