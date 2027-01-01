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
./agent-ej tool run_command command="ls -la /tmp"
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
./agent-ej tool download_file url="https://example.com/file.zip" dest="/tmp/file.zip"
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
./agent-ej tool adb_shell command="dumpsys battery"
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
./agent-ej tool adb_install apk_path="/tmp/app.apk"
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
./agent-ej tool read_axml path="AndroidManifest.xml"
./agent-ej tool axml_assemble src="AndroidManifest.xml" out="OutManifest.xml"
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
./agent-ej tool resign_apk path="app.apk" scheme="v1,v2,v3"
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

---

## 7. MT-parity Tools (archives, files, processes, terminal, FTP, icons)

These 21 tools are registered in `src/tools/tool_exec_ext.c` alongside the
native RE tools. `./agent-ej tools` is the authoritative list; if a newly added
name such as `ftp_client` is missing, the binary is older than the source and
should be rebuilt. Most return a JSON object with `status` (`0` success,
`-1`/`1` failure, depending on the module); parse the JSON rather than relying
only on the exit code.

### Archives — `archive_*`

`archive_list`, `archive_extract` and `archive_create` detect ZIP, TAR and
GZIP by content, not by extension. `archive_create` writes TAR or TAR.GZ;
use `zip_create` for ZIP. GZIP is a single stream and is listed as one synthetic
`<name>.out` entry, so decompress a `.tar.gz` before listing the TAR.

```bash
# Deterministic TAR / TAR.GZ (the .tar.gz extension enables gzip)
./agent-ej tool archive_create dir="/tmp/tree" out="/tmp/tree.tar"
./agent-ej tool archive_create dir="/tmp/tree" out="/tmp/tree.tar.gz"

# List a TAR (or a ZIP) entry by entry
./agent-ej tool archive_list path="/tmp/tree.tar"
./agent-ej tool archive_list path="/tmp/app.zip"

# A .tar.gz is one GZIP stream: decompress, then list the TAR
./agent-ej tool gzip_decompress path="/tmp/tree.tar.gz" out="/tmp/tree.tar"
./agent-ej tool archive_list path="/tmp/tree.tar"

# Safe extraction (unsafe paths are skipped and counted)
./agent-ej tool archive_extract path="/tmp/tree.tar" out="/tmp/tree_out" overwrite=1
```

Caps: TAR members and GZIP streams are capped at **1 GiB**; ZIP extraction
keeps its **256 MiB per-entry** cap. RAR, 7Z, XZ, BZIP2, password/AES archives
and ZIP64 are not supported.

### GZIP — `gzip_*`

```bash
./agent-ej tool gzip_compress path="/tmp/data.bin" out="/tmp/data.bin.gz" overwrite=1
./agent-ej tool gzip_decompress path="/tmp/data.bin.gz" out="/tmp/data.out" overwrite=1
./agent-ej tool gzip_decompress path="/tmp/big.gz" out="/tmp/big.out" max_out=268435456
```

`gzip_decompress` accepts concatenated members and validates each member's
CRC-32 and ISIZE. `max_out=0` or an omitted value means 1 GiB.

### DEX → JAR — `dex_to_jar`

```bash
./agent-ej tool dex_to_jar path="/tmp/classes.dex" out="/tmp/classes.jar"
```

Converts every class of a `.dex` image into a JVM `.class` file (major version
49, no StackMapTable) inside a ZIP/JAR archive. Each class goes through the
native DEX→Smali disassembler and the native smali parser, then a register to
locals translator emits JVM bytecode (moves, arithmetic, conversions, fields,
arrays, invokes, interface calls, branches, packed/sparse switches, try/catch
tables, static `ConstantValue` fields). The output is readable by `javap` and
loadable/run by a JVM.

### JAR → DEX — `jar_to_dex`

```bash
./agent-ej tool jar_to_dex path="/tmp/classes.jar" out="/tmp/classes.dex"
./agent-ej tool jar_to_dex path="/tmp/Foo.class" out="/tmp/foo.dex"
```

Converts every `.class` entry of a JAR (or a single `.class` file) back to DEX.
Each class is parsed with the native classfile reader, its JVM bytecode is
decoded and translated to smali with an operand-stack simulation, then
assembled by the native smali assembler. `StringConcatFactory.makeConcat*`
`invokedynamic` calls are rewritten to `StringBuilder` chains and
`multianewarray` is desugared through `java.lang.reflect.Array.newInstance`.
Classes using lambdas/method references (other `invokedynamic` bootstraps),
`jsr`/`ret` or method-handle constants are skipped and counted in the report
(`N classes, M skipped, K dex`). The output DEX round-trips through
`dex_to_jar` and loads on a JVM (`-Xverify:all`).

### DEX → Java — `decompile_java`

```bash
./agent-ej tool decompile_java path="/tmp/classes.dex" out="/tmp/java_out"

# APK / ZIP: every classes*.dex entry lands in the same tree
./agent-ej tool decompile_java path="/tmp/app.apk" out="/tmp/app_java"
```

Decompiles every class of a `.dex` image — or of every `classes*.dex` entry
of an `.apk`/`.zip` — into a Java source tree under `out` (one top-level `.java`
file per DEX class, package directories from the descriptor). Each class is disassembled to smali, lifted through typed
canonical register variables and a CFG-driven state machine (if/loops/switch
and try/catch ranges are structurable and compile), with numeric casts,
`String` concatenation chains, arrays (`fill-array-data`), fields, constructors
(including branched ones whose `super()`/`this()` call is the first instruction)
and static initializers. `move-exception` catch handlers use an
`instanceof` chain plus a generic `throws T` helper so checked exceptions do
not break compilation. Output compiles with `javac` and runs with the same
result as the original classes. Classes whose superclass is `java.lang.Enum`
become Java `enum` types: constants are recovered in declaration order from the
compiler-generated `<clinit>`, while constructors, `values`, `valueOf`, `$values`
and `$VALUES` are skipped (constructor arguments and constant bodies are not
lifted); methods with unsupported opcodes
(`invoke-polymorphic`, `invoke-custom`, method-handle constants) fall back to a
throwing stub and are counted as skipped.

### File utilities — hashes, rename, permissions, duplicates, usage, split/join

```bash
# Streaming MD5 + SHA-1 + SHA-256 + CRC-32
./agent-ej tool hash_file path="/sdcard/Download/app.apk" algo=all

# Dry-run first; prefix/suffix wrap the stem and keep the extension last.
# %d/%0Nd expands in either field.
./agent-ej tool batch_rename dir="/sdcard/Download" pattern="IMG_" replacement="photo_" \
    prefix="trip_%03d_" suffix="_edited" start=1 dry_run=1

# Octal mode; symlinks are never followed. 755, 0755 and 07777 are accepted.
# 0644 is still misparsed by the CLI argument layer (use 644). For a recursive
# directory change use a mode with execute (700/755), or the walk cannot descend.
./agent-ej tool chmod_path path="/sdcard/Download/script.sh" mode=755
./agent-ej tool chmod_path path="/sdcard/Download/script.sh" mode=0755
./agent-ej tool chmod_path path="/sdcard/Download/tree" mode=700 recursive=1

# Numeric uid/gid; -1 keeps an id. Foreign owners need root.
./agent-ej tool chown_path path="/sdcard/Download/file" uid=1000 gid=1000
./agent-ej tool chown_path path="/sdcard/Download/tree" uid=1000 gid=1000 recursive=1

# Byte-identical duplicate groups (size first, then SHA-256)
./agent-ej tool find_duplicates root="/sdcard/Download" min_size=1048576

# Apparent-size usage and the largest entries
./agent-ej tool disk_usage root="/sdcard/Download" depth=2 limit=20

# Streaming split into <prefix>.partNNN, then join
./agent-ej tool split_file path="/sdcard/Download/big.zip" out_prefix="/sdcard/Download/big.zip" chunk_size=1048576
./agent-ej tool join_file prefix="/sdcard/Download/big.zip" out="/sdcard/Download/big.joined" parts=4
```

Split parts are named `.part001`, `.part002`, … and neither split nor join
overwrites existing output. `find_duplicates` skips symlinks and hard-link
repeats and keeps at most 200,000 candidates. In `batch_rename`, `prefix` and
`suffix` wrap the stem and the extension stays last: `a.txt` with prefix
`pre_` and suffix `_x` becomes `pre_a_x.txt`; `b.tar.gz` becomes
`pre_b.tar_x.gz`.

### Processes — `proc_*`

```bash
./agent-ej tool proc_list sort=rss limit=20
./agent-ej tool proc_list filter="chrome" limit=50
./agent-ej tool proc_info pid=1234

# signal 0 only probes existence; 15 is SIGTERM, 9 is SIGKILL
./agent-ej tool proc_kill pid=1234 signal=0
./agent-ej tool proc_kill pid=1234 signal=15
```

`proc_list` sorts by `rss`, `cpu` or `pid` and clamps `limit` to 1–1000.
`proc_kill` refuses the caller and, without `force=1`, pid 1. Other UIDs'
`/proc` entries are often hidden on Android without root.

### Terminal — `term_exec`

```bash
./agent-ej tool term_exec command="uname -a; tty" timeout_ms=5000
```

Runs on a real PTY and returns combined stdout/stderr, `exit_code` and timeout
status. `timeout_ms` is 1–120000 (default 15000); status `124` means timeout and
status `1` means the engine failed. The CLI runs as the agent UID; the Android
Terminal screen adds a separate optional `/system/bin/su` ROOT toggle.

### FTP server — `ftp_serve`

```bash
./agent-ej tool ftp_serve root="/sdcard/Download" port=2121 duration_ms=30000 read_only=1
./agent-ej tool ftp_serve root="/sdcard/Download" port=0 user="ej" pass="secret" max_clients=4
```

Starts a plain FTP server, blocks for `duration_ms` (1–60000, default 5000),
then returns JSON with the bound port and URL. `port=0` picks an ephemeral
port; `user` empty or omitted means anonymous. **No TLS/FTPS or encryption**:
credentials and files cross the LAN in plaintext. The server lives only for the
call (CLI) or the app process (Android).

### FTP client — `ftp_client`

```bash
# Print the working directory and list a remote folder
./agent-ej tool ftp_client action=pwd host="192.168.1.10" port=21
./agent-ej tool ftp_client action=list host="192.168.1.10" port=21 remote="/pub"

# Download a file (local target is replaced atomically on success)
./agent-ej tool ftp_client action=get host="192.168.1.10" port=21 \
    user="ej" pass="secret" remote="/pub/app.apk" local="/sdcard/Download/app.apk"

# Upload, then rename, make a folder and delete
./agent-ej tool ftp_client action=put host="192.168.1.10" port=21 \
    local="/sdcard/Download/up.txt" remote="/upload/up.txt"
./agent-ej tool ftp_client action=rename host="192.168.1.10" port=21 remote="/upload/up.txt" to="/upload/done.txt"
./agent-ej tool ftp_client action=mkdir host="192.168.1.10" port=21 remote="/upload/archive"
./agent-ej tool ftp_client action=delete host="192.168.1.10" port=21 remote="/upload/done.txt"
```

Actions: `list`, `get`, `put`, `delete`, `rename`, `mkdir`, `pwd`. `port`
defaults to **2121**; pass `port=21` for a standard FTP server. The client is
**plaintext and passive-only** (EPSV first, then PASV); there is no TLS/FTPS,
SFTP, active PORT mode, NAT traversal or recursive transfer. Local and remote
paths are supplied by the caller. `get` writes a temp file and renames it after
a 2xx completion, replacing an existing local file. If `LIST` is refused the
client falls back to `NLST`, where sizes are unknown.

### APK launcher icon — `apk_icon_*`

```bash
./agent-ej tool apk_icon_list path="/sdcard/Download/app.apk"
./agent-ej tool apk_icon_replace path="/sdcard/Download/app.apk" \
    png="/sdcard/Download/icon.png" out="/sdcard/Download/app_icon.apk"

# Replace one specific raster entry, and sign with a private key
./agent-ej tool apk_icon_replace path="app.apk" png="icon.png" out="app_icon.apk" \
    entry="res/mipmap-xxhdpi-v4/ic_launcher.png" key="testkey.pem"
```

Only **raster** launcher icons are replaceable. Adaptive-icon XML entries and
`android:roundIcon` are listed but not rewritten. Old v1/v2/v3 signatures are
removed; without `key=` the output is unsigned, and with a key it is re-signed
(the built-in certificate is used when `cert=` is omitted).
