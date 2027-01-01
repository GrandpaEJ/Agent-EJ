# EJ Manager — Android app

A native APK toolkit for Android, built on the Agent-EJ C core (`libejcore`).
Think MT Manager, minus the agent: **Kotlin draws the UI, C does the file/format
work.**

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
│   ├── ej_jni_proc.c            # procList / procInfo / procKill
│   ├── ej_jni_term.c            # termOpen / termRead / termWrite / termExec
│   ├── ej_jni_archive.c         # archiveKind / archiveList / archiveExtract / gzip*
│   ├── ej_jni_fileutil.c        # hashFile / batchRename / chmod / chown / dupes / split
│   ├── ej_jni_ftp.c             # ftpStart / ftpStop / ftpStatus
│   ├── ej_jni_ftpclient.c       # ftpConnect / ftpList / ftpGet / ftpPut / ...
│   ├── ej_jni_apkicon.c         # apkIconList / apkIconReplace
│   ├── ej_jni_apk.c             # apk analysis, v1 -> align -> v2/v3 signing, repair
│   └── ej_jni_util.c            # JNI marshalling + one-time bridge context
├── app/src/main/java/org/agentej/android/
│   ├── Native.kt                # the whole native surface (externals only)
│   ├── Util.kt                  # formatting helpers (no I/O)
│   ├── AppManager.kt            # PackageManager detail/backup/.apks/root actions
│   ├── SplitInstaller.kt        # base+split scan and PackageInstaller session
│   ├── MainActivity.kt          # storage gate + navigation stack
│   └── ui/                      # Compose screens: browser, apk editor, viewer,
│                                #   Elf, Verify, Diagnostics, AppManager, Process,
│                                #   Terminal, Logcat, FileTools, Archive, Ftp,
│                                #   FtpClient, ApkIcon, SplitInstall
└── app/src/main/assets/keys/    # shipped self-signed debug key for "Sign"
```

## Division of labour

| Layer | Owns |
|-------|------|
| Kotlin | Compose rendering, navigation, `MANAGE_EXTERNAL_STORAGE` intent, coroutines |
| C (`libejcore.so`) | every filesystem call, ZIP/TAR/GZIP, AXML, ARSC, DEX, Smali, ELF, signatures (SHA-1/256, RSA, PKCS#7), APK verification/icons, process/terminal/FTP server+client and process/device metrics |

There is no `java.io.File` walking, no `ZipInputStream`, no Java cryptography:
the browser lists directories through `opendir`/`stat`, the APK tab reads the
central directory itself, and signing is the C pipeline
`apk_sign_v1 → zipalign → apk_sign_v2_v3`.

## Features (v1, non-agentic)

- Dark and light themes (semantic palette, drawer moon/sun toggle, matching
  status/navigation bars); root content colour is wired so unstyled `Text`
  never falls back to black
- Dual-pane file browser over `/sdcard` and app storage, with per-pane tab
  strips (`PaneTabs`), bookmarks, hidden dot-file toggle, sort, list/grid view,
  thumbnails, pane swap and `Folders/Files/Disk` stats
- ZIP/APK entry listing with compressed size + method; archive browsing inside
  the pane
- `AndroidManifest.xml` binary XML decoded to text (and re-encodable)
- `resources.arsc` string pool listing, in-place string patch, TOML dump
- DEX class list read straight from the header tables; tap a class for smali;
  **Dex → JAR** converts a `.dex` file to a JAR of JVM class files next to it
  (`Native.dexToJar` → `dex_to_jar` in `src/classfile/`); **JAR → DEX**
  converts a JAR (or one `.class` file) to DEX next to it (`Native.jarToDex` →
  `jar_to_dex` in `src/classfile/`); **Dex → Java** decompiles a `.dex` to a
  Java source tree in `/sdcard/EJ/projects/<name>_java` (`Native.decompileJava`
  → `decompile_dex` in `src/decompile/`);
  multi-dex editor with save-back, search, strings and a recently-opened list
- Native ELF viewer (`.so`/`.elf`/`.o` or an archive entry): report, sections,
  symbols and `DT_NEEDED`
- Native APK signature verification: v1/v2/v3/v3.1 verdicts, ZIP integrity,
  certificate SHA-256/subject and SDK range
- Process + device diagnostics: live RSS, peak RSS, VM size, process CPU, and
  device memory/swap/load/CPU deltas
- Extract APK, repack an unpacked tree, zipalign, sign (v1+v2+v3, built-in key)
- Binary resource repair for dex / arsc / axml
- **App manager** (`Route.AppManager`): user/system apps, search/sort, detail
  tabs, directory backup, EJ-compatible `.apks` bundle (`splits/*.apk`, no
  `toc.pb`), system uninstall prompt, `su` freeze/clear/force-stop, permission
  list, root component toggles and signer SHA-256
- **Split install** (`Route.SplitInstall`): a folder or `.apks`/`.xapk`/`.zip`
  streamed into one PackageInstaller session
- **File tools** (`Route.FileTools`): MD5/SHA-1/SHA-256/CRC32, batch rename,
  chmod/chown, duplicates, disk usage, split/join
- **Archive** (`Route.Archive`): ZIP/TAR/TAR.GZ/GZIP list, extract, create and
  gzip compress/decompress
- **Processes** (`Route.Processes`), **Terminal** (`Route.Terminal`, optional
  `su` root attempt with fallback) and **Logcat** (`Route.Logcat`)
- **FTP server** (`Route.Ftp`) and **FTP client** (`Route.FtpClient`): plaintext
  LAN share and passive client with list/get/put/delete/rename/mkdir/pwd
Audio/video/PDF files have no in-app viewer: tapping one hands it to the
system apps (`External.view`, MIME from the extension); inside an archive only
the hex view is offered. Text, hex, image, code/smali, archive, APK and DEX
viewers/editors are the built-in ones.
- **Extract APK** (`Route.ExtractApp`): MT-style installed-app picker; single-APK
  apps become `<label>_<version>.apk` in the chosen folder, split apps become a
  `<label>_<version>/` folder with base.apk + split APKs (never overwrites; `su`
  fallback when an APK is unreadable)
- **APK icon** (`Route.ApkIcon`): resolve and replace raster launcher icons

JNI-only surfaces (no Compose screen yet): `dexStats`, `dexRefs`, `dexDiff`.
Device-wide `sysinfoRead` is now used by the Diagnostics screen.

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

The debug build in the tree was produced on 2026-12-26: APK at
`app/build/outputs/apk/debug/app-debug.apk` (**12,761,233 bytes**), signed with
the v2 scheme (debug certificate SHA-256
`4b4dfb3686ee4787494833ebf23041d4d742d162380be84f5d712587cfaa93b2`). The
manifest reports versionName `0.10.0`, versionCode `10`; `apksigner verify
--verbose` reports v2 `true`.

## Verified on device / emulator

The 2026-11-29 rows are from the current native-RE/MT-parity batch; the
remaining rows were verified in an earlier device round.

| Check | Result |
|-------|--------|
| Gradle debug build | APK at `app/build/outputs/apk/debug/app-debug.apk`, 12,761,233 bytes (2026-12-26, versionName 0.10.0 / versionCode 10) |
| APK signature | `apksigner` v2 `true` (v1/v3/v3.1/v4 false); debug cert SHA-256 `4b4dfb36…cfaa93b2` |
| JNI exports | `nm -D` finds the earlier seven (`metricsRead`, `sysinfoRead`, `elfReport`, `verifyApk`, `dexStats`, `dexRefs`, `dexDiff`) plus `procList`/`procInfo`/`procKill`, `term*`, `archive*`/`gzip*`, `hashFile`/`batchRename`/`chmodPath`/`chownPath`/`findDuplicates`/`diskUsage`/`splitFile`/`joinFile`, `ftp*` (server and client), `apkIcon*` |
| Emulator launch | Installed the current APK (lastUpdate 23:40) and launched `MainActivity` (`Status: ok`); emulator `emulator-5554` |
| Screenshot-verified screens | App manager, Processes, Terminal (PTY `id`), File tools, Archive, FTP server, Diagnostics, drawer/tabs, single-pane MT-style list |

| Not individually screenshot-verified | FTP client, APK icon, Split install, Logcat |
| Verify / ELF screens | Compiled into the APK; routes not individually opened in the smoke run |
| Browser listing | 18 items in `/storage/emulated/0` |
| APK entries | 115 entries from a 10 MB APK |
| Manifest | AXML decoded to readable XML |
| ARSC | string pool listed |
| DEX | 5 dex files, class list + smali (`invoke-direct`, `.line`, annotations) |
| Extract | 115 files written to `*_unpacked/` |
| Sign | `apksigner verify -v` → v2 `true`, v3 `true`, zipalign `-c 4` OK |
| Native MT-parity tests | `./tests/run_all.sh`: 39 found, 38 pass, 0 fail, 1 skip (opt-in tracer) |

The screenshots are from the 2026-11-29 parity build; the Terminal ROOT toggle
and the App Manager BACKUP .APKS control were added after those captures.

## JNI and screens

JNI names follow `Java_org_agentej_android_Native_<method>`. `Native.kt` is the
complete Kotlin surface; `libejcore.so` owns all file, archive, DEX, ELF,
signature, process, terminal, FTP and measurement work. The new JNI units are:

| File | Functions |
|---|---|
| `ej_jni_proc.c` | `procList`, `procInfo`, `procKill` |
| `ej_jni_term.c` | `termOpen`, `termRead`, `termWrite`, `termResize`, `termClose`, `termExec` |
| `ej_jni_archive.c` | `archiveKind`, `archiveList`, `archiveExtract`, `archiveCreate`, `gzipCompress`, `gzipDecompress` |
| `ej_jni_fileutil.c` | `hashFile`, `batchRename`, `chmodPath`, `chownPath`, `findDuplicates`, `diskUsage`, `splitFile`, `joinFile` |
| `ej_jni_ftp.c` | `ftpStart`, `ftpStop`, `ftpStatus` |
| `ej_jni_ftpclient.c` | `ftpConnect`, `ftpClose`, `ftpPwd`, `ftpCwd`, `ftpList`, `ftpDownload`, `ftpUpload`, `ftpDelete`, `ftpRename`, `ftpMkdir` |
| `ej_jni_apkicon.c` | `apkIconList`, `apkIconReplace` |

The earlier units `ej_jni_elf.c`, `ej_jni_verify.c`, `ej_jni_dexan.c`,
`ej_jni_metrics.c` and `ej_jni_sysinfo.c` remain unchanged.

The newer screens and their routes are:

| Screen | Route | Drawer label / entry |
|---|---|---|
| `AppManagerScreen` | `Route.AppManager` | **App manager** — installed apps, backups, root actions |
| `ProcessScreen` | `Route.Processes` | **Processes** — live `/proc`, kill |
| `TerminalScreen` | `Route.Terminal` | **Terminal** — PTY shell with optional `su` ROOT attempt |
| `LogcatScreen` | `Route.Logcat` | **Logcat** — live log |
| `FileToolsScreen` | `Route.FileTools` | **File tools** — hash, rename, duplicates |
| `ArchiveScreen` | `Route.Archive` | **Archive** — TAR, GZIP, ZIP |
| `FtpScreen` | `Route.Ftp` | **FTP server** — share over LAN |
| `FtpClientScreen` | `Route.FtpClient` | **FTP client** — connect to a server |
| `ApkIconScreen` | `Route.ApkIcon` | **APK icon** — replace launcher icons |
| `SplitInstallScreen` | `Route.SplitInstall` | **Split install** — install `.apks`/`.xapk` |

Existing screens:

- `ElfScreen` (`Route.Elf(Target)`) opens for `.so`/`.elf`/`.o` files and
  archive entries, with Info / Sections / Symbols / Needed tabs. It requests
  up to 20,000 symbols and renders 2,000 rows.
- `VerifyScreen` (`Route.Verify(path)`) opens from an APK's **Verify
  signature** action. It shows VERIFIED / PARTIAL / NOT VERIFIED, the four
  scheme rows, ZIP integrity, certificate fields and the SDK range. `PARTIAL`
  means only v1 digests are consistent; the CMS signature is not verified.
- `DiagnosticsScreen` (`Route.Diagnostics`, drawer → **Diagnostics**) polls
  `metricsRead()` and `sysinfoRead()` once per second; it shows process and
  device-wide metrics.
- `dexStats`, `dexRefs` and `dexDiff` return JSON (or `-1<TAB>detail`) but are
  not wired to screens yet.

The browser itself has no top-level route: `Commander` owns two `Pane`
instances, and `PaneTabs` (`BrowserTabs.kt`) renders a tab strip **per pane**
with new-tab and close controls. The bottom bar swaps panes.

`FileKinds` classifies ELF by extension (`.so`, `.elf`, `.o`); the native
parser still checks the ELF magic, so a misnamed file simply fails to parse.

## Native targeting notes

- `-Wl,-z,max-page-size=16384` so the .so loads on 16 KB-page devices (Android 15+)
- `ANDROID_STL=none`: the core is plain C11 + bionic, no C++ runtime
- `src/tools`, `src/core/{main,agent,logger}.c`, `src/net/{http,telegram}.c`
  and `src/android/adb` are excluded from the .so — they pull in cJSON, sockets
  and the agent loop. The app links the format/crypto core plus
  `src/core/{metrics,arena,mmap_file,sysinfo,procman,term,md5,fileutil*}.c`
  and `src/net/{ftp_server,ftp_client}*.c`.
- The debug APK and `libejcore.so` were built, installed and launched on an
  emulator on 2026-11-29. Screenshots were captured for App manager,
  Processes, Terminal, File tools, Archive, FTP server, Diagnostics and the
  drawer/tabs. FTP client, APK icon, Split install and Logcat were not
  individually screenshot-verified.
- The in-app audio/video and PDF viewers were removed (they were Android
  platform `MediaPlayer`/`VideoView`/`PdfRenderer` code, not native C and not
  MT/NP features). Audio, video and PDF files now open through system apps, or
  the hex viewer inside an archive.
