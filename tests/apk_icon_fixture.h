#ifndef TEST_APK_ICON_FIXTURE_H
#define TEST_APK_ICON_FIXTURE_H

#include <stdint.h>

#define APK_ICON_TEST_OLD_PNG_LEN 16
#define APK_ICON_TEST_NEW_PNG_LEN 70
#define APK_ICON_TEST_WEBP_LEN 16

extern const uint8_t apk_icon_test_old_png[APK_ICON_TEST_OLD_PNG_LEN];
extern const uint8_t apk_icon_test_new_png[APK_ICON_TEST_NEW_PNG_LEN];
extern const uint8_t apk_icon_test_webp[APK_ICON_TEST_WEBP_LEN];

/* Builds a small APK with binary AXML, resources.arsc (mdpi/hdpi/anydpi
 * mipmap/ic_launcher), two PNG entries, an adaptive XML, classes.dex and an
 * old META-INF signature file. with_icon=0 omits android:icon. */
int apk_icon_test_make_apk(const char *path, int with_icon);

#endif
