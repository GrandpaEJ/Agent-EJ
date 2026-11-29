# Agent-EJ CLI Tools Guide

Agent-EJ provides a powerful set of built-in tools that are heavily utilized by the autonomous AI, but are also fully accessible via the Command Line Interface (CLI). 

These tools cover File System operations, System level executions, Network integrations, and advanced Android/APK Reverse Engineering tasks.

---

## 1. File System Tools (`tool_fs.c`)

### `read_file`
Reads the content of a specified file.
```bash
./agent-ej tool read_file path="/path/to/file.txt"
```

### `write_file`
Writes or overwrites content into a file.
```bash
./agent-ej tool write_file path="/path/to/file.txt" content="Hello World"
```

### `list_dir`
Lists all files and subdirectories in a directory.
```bash
./agent-ej tool list_dir path="/path/to/dir"
```

### `delete_file`
Deletes a file or recursively removes a directory.
```bash
./agent-ej tool delete_file path="/path/to/remove"
```

### `search_file`
Runs a recursive `grep` for a content pattern inside a directory or file.
```bash
./agent-ej tool search_file path="/search/dir" pattern="TODO"
```

---

## 2. System Tools (`tool_sys.c`)

### `run_command`
Executes a raw shell command. (Requires sandbox/safety checks depending on environment).
```bash
./agent-ej tool run_command cmd="ls -la /tmp"
```

### Dynamic skills
Skills are not invoked through a generic `dynamic_skill` name. A skill's
registered schema name is the tool name; its arguments become `ARG_*`
environment variables for the script. Run `./agent-ej tools` to see the
schemas currently loaded from `skills/`, then call a skill by that name.

---

## 3. Network Tools (`tool_net.c`)

### `download_file`
Downloads a file from a URL to the local filesystem.
```bash
./agent-ej tool download_file url="https://example.com/file.zip" path="/tmp/file.zip"
```

---

## 4. Android Debug Bridge (ADB) Tools (`tool_adb.c`)

Agent-EJ implements its own ADB protocol client to communicate directly with ADB daemons (`adbd`) over TCP/IP or localhost, bypassing the need for the external `adb` binary.

### `adb_devices`
Lists all connected Android devices/emulators.
```bash
./agent-ej tool adb_devices
```

### `adb_shell`
Executes a shell command directly on the connected Android device.
```bash
./agent-ej tool adb_shell cmd="dumpsys battery"
```

### `adb_push` / `adb_pull`
Transfers files to and from the Android device.
```bash
./agent-ej tool adb_push local="/tmp/file.txt" remote="/sdcard/file.txt"
./agent-ej tool adb_pull remote="/sdcard/file.txt" local="/tmp/file.txt"
```

### `adb_install` / `adb_uninstall`
Installs or uninstalls an APK on the device.
```bash
./agent-ej tool adb_install path="/tmp/app.apk"
./agent-ej tool adb_uninstall package="com.example.app"
```

---

## 5. APK & Reverse Engineering Tools (`tool_apk.c`, `tool_dex.c`, `tool_axml.c`)

### `decode_apk`
Fully decompiles an APK, producing `AndroidManifest.xml` and `smali` directories.
```bash
./agent-ej tool decode_apk path="target.apk" out_dir="/tmp/out"
```

### `build_apk`
Re-compiles smali files, packages the APK, zip-aligns, and signs it.
```bash
./agent-ej tool build_apk src_dir="/tmp/out" out_apk="new.apk" key_path="testkey.pem"
```

### `analyze_apk`
Provides a structural overview of the APK without extracting it fully to disk.
```bash
./agent-ej tool analyze_apk path="target.apk"
```

### `read_axml` / `axml_assemble`
Decodes binary `AndroidManifest.xml` into readable XML, or compiles standard XML back into binary.
```bash
./agent-ej tool read_axml path="AndroidManifest.xml" out_dir="/tmp/"
./agent-ej tool axml_assemble in_xml="AndroidManifest.xml" out_bin="OutManifest.xml"
```

### `disasm_dex` / `smali_assemble` / `read_dex`
Raw DEX-to-Smali and Smali-to-DEX operations.
```bash
./agent-ej tool smali_assemble src_dir="smali/" out_dex="classes.dex"
./agent-ej tool read_dex path="classes.dex" out_dir="smali/"
```

### `resign_apk`
Signs an existing ZIP/APK file natively.
```bash
./agent-ej tool resign_apk path="app.apk" key="key.pem" cert="cert.pem"
```

### `zipalign`
Aligns uncompressed resources inside a ZIP/APK to 4-byte boundaries to reduce memory mapping overhead on Android.
```bash
./agent-ej tool zipalign in="app.apk" out="aligned.apk" align=4
```

---

## 6. Native Analysis, Verification & Diagnostics Tools

These names are registered in `src/tools/tool_exec_ext.c` (schemas in
`tool_schema_extra.c`, except the `apk_verify` dispatch alias). If
`./agent-ej tools` does not list them, the binary is older than the source;
rebuild with `make`. Full field/cap documentation is in
[NATIVE_RE_TOOLS.md](NATIVE_RE_TOOLS.md).

### `elf_info`
Reads an ELF header, sections, segments, symbols count, needed libraries,
soname and security flags. Use `path=` for a file, or `apk=` + `entry=` (or
`path=` + `entry=`) for an archive entry.
```bash
./agent-ej tool elf_info path="libfoo.so"
./agent-ej tool elf_info apk="app.apk" entry="lib/arm64-v8a/libfoo.so"
```

### `elf_symbols`
Lists `BIND<TAB>TYPE<TAB>0xVALUE<TAB>SIZE<TAB>NAME` rows. Optional filters:
`name=` (substring), `bind=` (`LOCAL`/`GLOBAL`/`WEAK`/`UNIQUE`), `type=`
(`NOTYPE`/`OBJECT`/`FUNC`/`SECTION`/`FILE`/`COMMON`/`TLS`/`IFUNC`) and
`limit=` (default 2000, max 50000).
```bash
./agent-ej tool elf_symbols path="libfoo.so" bind=GLOBAL type=FUNC limit=100
```

### `elf_needed`
Lists `DT_NEEDED` libraries (cap 4096) and the `DT_SONAME`.
```bash
./agent-ej tool elf_needed path="libfoo.so"
```

### `elf_strings`
Scans printable ASCII strings with file offsets. This is a raw byte scan, so
it also works on a DEX or any non-empty binary, not only a valid ELF.
Parameters: `min=` (2–256, default 4), `limit=` (1–50000, default 5000),
`filter=` (case-sensitive substring) and `offset=` (start byte).
```bash
./agent-ej tool elf_strings apk="app.apk" entry="classes.dex" min=8 filter="http"
```

### `verify_apk` / `apk_verify`
Native APK integrity and signature report. `verify_apk` is the schema name;
`apk_verify` is a dispatch alias. `status:0` only means the file was readable;
read the verdicts. v1 checks digest consistency but **not** the PKCS#7/CMS
signature.
```bash
./agent-ej tool verify_apk path="app.apk"
./agent-ej tool apk_verify path="app.apk"
```
Fields: `status`, `v1`, `v2`, `v3`, `v31`, `zip_ok`, `cert_count`,
`cert_sha256`, `cert_subject`, `min_sdk`, `max_sdk`, `error`. Scheme verdicts
use `1` pass, `0` failed/unverifiable, `-1` absent (v1 uses `0` for absent).

### `dex_stats`
Counts classes, methods, fields, strings, types, protos, code items,
instructions, try/catch blocks, instruction references and access-flag
categories. Input: `path=` or `apk=`, plus optional `entry=` (default
`classes.dex`, else the first `classesN.dex`).
```bash
./agent-ej tool dex_stats path="classes.dex"
./agent-ej tool dex_stats apk="app.apk" entry="classes2.dex"
```

### `dex_refs`
Queries callers of a method, methods matching a substring, or callees of a
class. Exactly one mode: `method=`, `find=` (alias `query=`) or `class=`.
`limit=` defaults to 100 and caps at 1000. Each query rescans code; there is no
persistent xref index.
```bash
./agent-ej tool dex_refs apk="app.apk" method="Lcom/example/Foo;->add(II)I" limit=50
./agent-ej tool dex_refs path="classes.dex" find="Foo;->" limit=20
./agent-ej tool dex_refs path="classes.dex" class="Lcom/example/Foo;" limit=100
```

### `dex_diff`
Semantic diff of two DEX images: added/removed classes and methods/fields, and
methods whose instruction/try body changed. `path=` and `path_b=` are required;
`entry=` / `entry_b=` select archive entries. At most 50 examples per category;
debug info is ignored.
```bash
./agent-ej tool dex_diff path="old.apk" path_b="new.apk"
```

### `zip_list` / `zip_info`
`zip_list` reports every entry (name, sizes, method, CRC-32, dir flag).
`zip_info` reports totals, ratio, EOCD/central-directory offsets, duplicates,
encryption, unsafe paths, dirs and the ZIP64 flag.
```bash
./agent-ej tool zip_list path="app.apk"
./agent-ej tool zip_info path="app.apk"
```

### `zip_extract`
Safely extracts all or one entry. Rejects zip-slip/absolute/backslash/symlink
entries, writes files mode `0600` and dirs `0700`, and skips collisions unless
`overwrite=1`. `strip=` removes leading path components. A declared
uncompressed size over 1 GiB is skipped.
```bash
./agent-ej tool zip_extract path="app.apk" out="/tmp/app_unpacked"
./agent-ej tool zip_extract path="app.apk" out="/tmp/one" entry="classes.dex" overwrite=1
```

### `zip_create`
Creates a ZIP32 archive from a directory in deterministic sorted order.
`compress=1` deflates when it shrinks, otherwise stores; `align=` (0–4096,
default 0) pads stored entries. It refuses to write inside the input directory.
```bash
./agent-ej tool zip_create dir="/tmp/tree" out="/tmp/out.zip" compress=1 align=4
```

### `zip_test`
Decodes every entry and verifies CRC, sizes and method. Reports `rc:1` and a
`bad` list for failures; parse the JSON, because the CLI only maps a numeric
`status` field to the exit code (the ZIP tools use `rc`).
```bash
./agent-ej tool zip_test path="app.apk"
```

### `sysinfo`
Device-wide `/proc` snapshot: memory, swap, load, uptime and CPU. `interval_ms`
is 0–2000 (default 200); `cores=1` adds per-core percentages. This is
device-wide, not the agent process; for per-process metrics see
`EJ_METRICS=1` below.
```bash
./agent-ej tool sysinfo
./agent-ej tool sysinfo interval_ms=500 cores=1
```

### `EJ_METRICS` (environment, not a tool)
Set to any non-empty value other than `0` to append one `tool_metrics` line to
`agent-ej.log` per `tools_execute()` call. The measured fields
(`tool`, `wall_ms`, `cpu_ms`, `rss_kb`, `peak_rss_kb`, `rss_delta_kb`) are
inside the escaped `details` string of the outer log object.
```bash
EJ_METRICS=1 ./agent-ej tool elf_info path="libfoo.so" >/dev/null
tail -1 agent-ej.log
```
