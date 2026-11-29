# EJ Manager — Android app

A native APK toolkit for Android, built on the Agent-X C core. Think MT Manager,
minus the agent: **Kotlin draws the UI, C does every operation.**

```
android/
├── app/src/main/cpp/            # libejcore.so  — all real work
│   ├── ej_jni_fs.c              # listDir, stat, read/write, mkdir, delete, rename, copy
│   ├── ej_jni_zip.c             # zip entries, read entry, extract, repack tree, zipalign
│   ├── ej_jni_axml.c            # binary XML -> text, text -> binary XML, axml repair
│   ├── ej_jni_arsc.c            # string pool listing, in-place string patch, TOML dump
│   ├── ej_jni_dex.c             # class list, class -> smali, dex dump, smali -> dex
│   ├── ej_jni_dexan.c           # dexStats / dexRefs / dexDiff
│   ├── ej_jni_elf.c             # elfReport / elfSections / elfSymbols / elfNeeded
│   ├── ej_jni_verify.c          # verifyApk native signature verdict
│   ├── ej_jni_metrics.c         # metricsRead (process RSS/CPU)
│   ├── ej_jni_sysinfo.c         # sysinfoRead (device /proc snapshot)
│   ├── ej_jni_apk.c             # apk analysis, v1 -> align -> v2/v3 signing, repair
│   └── ej_jni_util.c            # JNI marshalling + one-time bridge context
├── app/src/main/java/org/agentej/android/
│   ├── Native.kt                # the whole native surface (externals only)
│   ├── Util.kt                  # formatting helpers (no I/O)
│   ├── MainActivity.kt          # storage gate + navigation stack
│   └── ui/                      # Compose screens: browser, apk editor, viewer,
│                                #   ElfScreen, VerifyScreen, DiagnosticsScreen
└── app/src/main/assets/keys/    # shipped self-signed debug key for "Sign"
```

## Division of labour

| Layer | Owns |
|-------|------|
| Kotlin | Compose rendering, navigation, `MANAGE_EXTERNAL_STORAGE` intent, coroutines |
| C (`libejcore.so`) | every filesystem call, ZIP, AXML, ARSC, DEX, Smali, ELF, signatures (SHA-1/256, RSA, PKCS#7), APK verification and process metrics |

There is no `java.io.File` walking, no `ZipInputStream`, no Java cryptography:
the browser lists directories through `opendir`/`stat`, the APK tab reads the
central directory itself, and signing is the C pipeline
`apk_sign_v1 → zipalign → apk_sign_v2_v3`.

## Features (v1, non-agentic)

- Dual-purpose file browser over `/sdcard` and app storage, dirs-first sorting
- ZIP/APK entry listing with compressed size + method
- `AndroidManifest.xml` binary XML decoded to text (and re-encodable)
- `resources.arsc` string pool listing, in-place string patch, TOML dump
- DEX class list read straight from the header tables; tap a class for smali
- Native ELF viewer (`.so`/`.elf`/`.o` or an archive entry): report, sections,
  symbols and `DT_NEEDED`
- Native APK signature verification: v1/v2/v3/v3.1 verdicts, ZIP integrity,
  certificate SHA-256/subject and SDK range
- Process diagnostics: live RSS, peak RSS, VM size and CPU for this app process
- Extract APK, repack an unpacked tree, zipalign, sign (v1+v2+v3, built-in key)
- Binary resource repair for dex / arsc / axml

JNI-only surfaces (no Compose screen yet): `dexStats`, `dexRefs`, `dexDiff`
and device-wide `sysinfoRead`.

## Build

Requirements from `app/build.gradle.kts`: **NDK 27.2.12479018**, **CMake
3.22.1**, compileSdk/targetSdk **35** (`platforms;android-35`), minSdk 26,
JDK 17. The Gradle wrapper (Gradle 8.9) is committed; earlier revisions had
no wrapper.

Install the SDK components once (or let Android Studio do it):

```bash
sdkmanager "platforms;android-35" "ndk;27.2.12479018" "cmake;3.22.1"
```

Gradle needs the SDK location. Create `android/local.properties` (ignored by
git) with `sdk.dir=`, or export `ANDROID_HOME`:

```properties
sdk.dir=/home/you/Android/Sdk
```

```bash
cd android
./gradlew :app:assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb shell appops set org.agentej.android MANAGE_EXTERNAL_STORAGE allow
```

The debug build was verified on 2026-11-29: `BUILD SUCCESSFUL`, APK at
`app/build/outputs/apk/debug/app-debug.apk` (12,830,857 bytes), signed with
the v2 scheme (debug certificate SHA-256
`4b4dfb3686ee4787494833ebf23041d4d742d162380be84f5d712587cfaa93b2`).

## Verified on device / emulator

The 2026-11-29 rows are from the current native-RE batch; the remaining rows
were verified in an earlier device round.

| Check | Result |
|-------|--------|
| Gradle debug build | `BUILD SUCCESSFUL`; `app-debug.apk` 12,830,857 bytes |
| APK signature | `apksigner` v2 `true`; debug cert SHA-256 `4b4dfb36…cfaa93b2` |
| JNI exports | `nm -D` finds all seven new `Java_org_agentej_android_Native_*` symbols (`metricsRead`, `sysinfoRead`, `elfReport`, `verifyApk`, `dexStats`, `dexRefs`, `dexDiff`) |
| Emulator launch | `MainActivity` started and loaded `libejcore.so` |
| Diagnostics screen | Compiled; **not screenshot-verified** because drawer automation failed |
| Verify / ELF screens | Compiled into the APK; routes not individually opened in the smoke run |
| Browser listing | 18 items in `/storage/emulated/0` |
| APK entries | 115 entries from a 10 MB APK |
| Manifest | AXML decoded to readable XML |
| ARSC | string pool listed |
| DEX | 5 dex files, class list + smali (`invoke-direct`, `.line`, annotations) |
| Extract | 115 files written to `*_unpacked/` |
| Sign | `apksigner verify -v` → v2 `true`, v3 `true`, zipalign `-c 4` OK |

## JNI and screens

JNI names follow `Java_org_agentej_android_Native_<method>`. `Native.kt` is the
complete Kotlin surface; `libejcore.so` owns all file, archive, DEX, ELF,
signature and measurement work. The new JNI units are `ej_jni_elf.c`
(`elfReport`/`elfSections`/`elfSymbols`/`elfNeeded`), `ej_jni_verify.c`
(`verifyApk`), `ej_jni_dexan.c` (`dexStats`/`dexRefs`/`dexDiff`),
`ej_jni_metrics.c` (`metricsRead`) and `ej_jni_sysinfo.c` (`sysinfoRead`).

- `ElfScreen` (`Route.Elf(Target)`) opens for `.so`/`.elf`/`.o` files and
  archive entries, with Info / Sections / Symbols / Needed tabs. It requests
  up to 20,000 symbols and renders 2,000 rows.
- `VerifyScreen` (`Route.Verify(path)`) opens from an APK's **Verify
  signature** action. It shows VERIFIED / PARTIAL / NOT VERIFIED, the four
  scheme rows, ZIP integrity, certificate fields and the SDK range. `PARTIAL`
  means only v1 digests are consistent; the CMS signature is not verified.
- `DiagnosticsScreen` (`Route.Diagnostics`, drawer → **Diagnostics**) polls
  `metricsRead()` once per second. It is process-only, not device-wide.
- `dexStats`, `dexRefs`, `dexDiff` and `sysinfoRead` return JSON (or
  `-1<TAB>detail`) but are not wired to screens yet.

`FileKinds` classifies ELF by extension (`.so`, `.elf`, `.o`); the native
parser still checks the ELF magic, so a misnamed file simply fails to parse.

## Native targeting notes

- `-Wl,-z,max-page-size=16384` so the .so loads on 16 KB-page devices (Android 15+)
- `ANDROID_STL=none`: the core is plain C11 + bionic, no C++ runtime
- `src/tools`, `src/net`, `src/core/{main,agent,logger}.c` and
  `src/android/adb` are excluded from the .so — they pull in cJSON, sockets
  and the agent loop. The app links the format/crypto core plus
  `src/core/{metrics,arena,mmap_file,sysinfo}.c`.
- The debug APK and `libejcore.so` were built and loaded on an emulator on
  2026-11-29. The new ELF/Verify/Diagnostics screens compile; only the
  app launch and library load were confirmed, not each screen's contents.
  The Diagnostics drawer screenshot remains an explicit gap.
