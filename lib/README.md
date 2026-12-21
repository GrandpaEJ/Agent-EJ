# libejcore — the shared core

`lib/core_sources.txt` is the single source of truth for the non-agentic C core
that both front-ends share:

```
                 lib/core_sources.txt  (168 .c files)
                    /                         \
   top-level Makefile                    android/app/src/main/cpp/CMakeLists.txt
   `make lib`  -> libejcore.a            libejcore.so  (JNI, EJ Manager)
   `make release` -> agent-ej CLI
```

## What is inside

- `src/formats/*` — ZIP, TAR, GZIP, ELF parsers/writers
- `src/core/*` helpers — arena, mmap, metrics, sysinfo, procman, term, md5, fileutil*
- `src/net/ftp_*` — plaintext FTP server and client
- `src/android/*` — AXML, ARSC, DEX, Smali (assembler + disassembler), APK
  build/decode/sign/verify/icon/sigkill
- `src/crypto/*` — SHA-1, SHA-256, RSA, DER, base64

## What is excluded (and why)

- `src/tools/*` — CLI wrappers; they pull in cJSON and the AI agent tool registry
- `src/core/{main,agent,logger}.c` — CLI entry / agent loop
- `src/net/{http,telegram}.c` — agent networking
- `src/android/adb/*` — Linux host ADB client

The Android app has its own JNI layer in `android/app/src/main/cpp/ej_jni_*.c`
which compiles against the same core and links into `libejcore.so`.

## Rules

1. **Add a core file once**, to `lib/core_sources.txt`. Both builds read it; do
   not duplicate the list in the Makefile or CMake.
2. Files here must stay **C11 + POSIX/bionic, no heap-hungry globals, no
   external deps** — they run on Android too (`ANDROID_STL=none`).
3. Keep each `.c` under the 250-LOC Small File Rule from `AGENTS.md`.
4. Build both sides after a change:

```bash
make clean && make release && make lib     # CLI + host libejcore.a
cd android && ./gradlew :app:assembleDebug # NDK build of libejcore.so
```
