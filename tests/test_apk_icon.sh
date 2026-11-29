#!/usr/bin/env bash
# Native APK launcher-icon tests.
#
# Builds tests/test_apk_icon.c with ASan+UBSan against the new module and the
# existing ZIP/AXML/ARSC readers, runs its self-contained fixture (binary AXML
# + resources.arsc + ZIP), then exercises a real APK: a fresh aapt2 fixture
# with two density PNGs when the Android SDK is present, otherwise the debug
# APK or any apk/*.apk already in the tree.
set -eu

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="/tmp/opencode/apkicon-work/run-$$"
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"
CFLAGS="-std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -Wall -Wextra -Werror \
-fsanitize=address,undefined -fno-sanitize-recover=all \
-I$ROOT/include -I$ROOT/src/android/smali -I$ROOT/src/android/arsc"

SRCS="$ROOT/src/android/apk/format_apk_icon.c
$ROOT/src/android/apk/format_apk_icon_arsc.c
$ROOT/src/android/apk/format_apk_icon_manifest.c
$ROOT/src/formats/zip/format_zip.c
$ROOT/src/formats/zip/format_zip_write.c
$ROOT/src/formats/zip/format_zip_extract.c
$ROOT/src/formats/zip/format_zip_inflate.c
$ROOT/src/formats/zip/format_zip_deflate.c
$ROOT/src/formats/zip/format_zip_huff.c
$ROOT/src/android/axml/format_axml_parse.c
$ROOT/src/android/axml/format_axml_strings.c
$ROOT/src/android/arsc/format_arsc_parse.c
$ROOT/src/android/arsc/format_arsc_pool.c
$ROOT/src/android/arsc/format_arsc_bounds.c
$ROOT/src/android/arsc/format_arsc_lookup.c"

$CC $CFLAGS -o "$WORK/test_apk_icon" "$ROOT/tests/test_apk_icon.c" \
    "$ROOT/tests/apk_icon_fixture.c" $SRCS || {
    echo "could not build test_apk_icon" >&2
    exit 2
}

find_aapt2() {
    for d in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "$HOME/Android/Sdk"; do
        [ -n "$d" ] || continue
        p=$(ls "$d"/build-tools/*/aapt2 2>/dev/null | tail -n 1 || true)
        [ -n "$p" ] && { printf '%s' "$p"; return 0; }
    done
    return 1
}

find_jar() {
    for d in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "$HOME/Android/Sdk"; do
        [ -n "$d" ] || continue
        p=$(ls "$d"/platforms/android-*/android.jar 2>/dev/null | tail -n 1 || true)
        [ -n "$p" ] && { printf '%s' "$p"; return 0; }
    done
    return 1
}

AAPT2=""
JAR=""
APK=""
if AAPT2=$(find_aapt2) && JAR=$(find_jar) && command -v base64 >/dev/null 2>&1; then
    mkdir -p "$WORK/res/mipmap-mdpi" "$WORK/res/mipmap-hdpi"
    printf '%s' 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNgYPj/HwADAgH/5ncLrgAAAABJRU5ErkJggg==' \
        | base64 -d > "$WORK/new.png"
    cp "$WORK/new.png" "$WORK/res/mipmap-mdpi/ic_launcher.png"
    cp "$WORK/new.png" "$WORK/res/mipmap-hdpi/ic_launcher.png"
    cat > "$WORK/AndroidManifest.xml" <<'XML'
<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="com.test.icon">
  <application android:icon="@mipmap/ic_launcher" android:label="Icon Test" />
</manifest>
XML
    if "$AAPT2" compile --dir "$WORK/res" -o "$WORK/res.zip" >/dev/null 2>&1 &&
       "$AAPT2" link -o "$WORK/real.apk" -I "$JAR" --manifest "$WORK/AndroidManifest.xml" \
           "$WORK/res.zip" >/dev/null 2>&1; then
        APK="$WORK/real.apk"
    else
        echo "skip - aapt2 could not link a fixture APK" >&2
        AAPT2=""
    fi
fi

if [ -z "$APK" ] && [ -f "$ROOT/android/app/build/outputs/apk/debug/app-debug.apk" ]; then
    APK="$ROOT/android/app/build/outputs/apk/debug/app-debug.apk"
fi
if [ -z "$APK" ]; then
    for p in "$ROOT"/apk/*.apk; do
        [ -f "$p" ] || continue
        APK="$p"
        break
    done
fi

if [ -n "$APK" ]; then
    echo "# real fixture: $APK"
    ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:allocator_may_return_null=1 \
    UBSAN_OPTIONS=halt_on_error=1 \
        "$WORK/test_apk_icon" "$WORK" "$APK" || {
        echo "FAIL: apk icon integration test" >&2
        exit 1
    }
else
    echo "skip - no real APK fixture; self-contained fixture only" >&2
    ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:allocator_may_return_null=1 \
    UBSAN_OPTIONS=halt_on_error=1 \
        "$WORK/test_apk_icon" "$WORK" || {
        echo "FAIL: apk icon unit test" >&2
        exit 1
    }
fi

# A real aapt2 fixture additionally proves the output still parses and that
# both density icons now carry exactly the replacement bytes.
if [ -n "$AAPT2" ] && [ "$APK" = "$WORK/real.apk" ]; then
    if "$AAPT2" dump badging "$WORK/real-out.apk" 2>/dev/null | grep -q "application-icon"; then
        echo "ok - aapt2 dump badging still reads application icons"
    else
        echo "FAIL: aapt2 dump badging rejected the replaced APK" >&2
        exit 1
    fi
    if command -v unzip >/dev/null 2>&1; then
        unzip -t "$WORK/real-out.apk" >/dev/null || {
            echo "FAIL: unzip -t rejected the replaced APK" >&2
            exit 1
        }
        for d in res/mipmap-mdpi-v4/ic_launcher.png res/mipmap-hdpi-v4/ic_launcher.png; do
            unzip -p "$WORK/real-out.apk" "$d" | cmp - "$WORK/new.png" >/dev/null || {
                echo "FAIL: $d does not hold the replacement bytes" >&2
                exit 1
            }
        done
        echo "ok - both density icons carry the replacement PNG"
    fi
fi

echo "== apk icon test: pass =="
