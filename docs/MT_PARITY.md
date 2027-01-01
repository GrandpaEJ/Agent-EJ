# MT Manager parity — honest feature matrix

This document compares EJ Manager (the Android app) and the Agent-EJ CLI with the
MT Manager workflows they are meant to cover. "Parity" here means a comparable
**workflow built on the native C core**, not identical UI or binary compatibility.
MT Manager itself is closed-source; no MT code or libraries are used.

Status legend:

- **Implemented** — the workflow works end to end inside the stated limits.
- **Partial** — the core workflow exists, but a named MT capability is missing or
  platform-restricted.
- **Not implemented** — absent by design or not built yet.

Everything below was checked against `./agent-ej tools`, the tool dispatch in
`src/tools/tool_exec_ext.c`, `MainActivity.kt` / `Drawer.kt`, and a run of
`./tests/run_all.sh` on 2026-11-29. Runtime gaps are listed at the end.

## Where the surfaces live

| MT area | CLI tools | Android screen / route |
|---|---|---|
| File manager | `list_dir`, `find_files`, `zip_*`, `archive_*` | `Commander` + `Pane`, per-pane `PaneTabs` (no route) |
| App manager | — (Android PackageManager APIs) | `AppManagerScreen`, `Route.AppManager` |
| Extract APK | — (Android PackageManager APIs) | `ExtractAppScreen`, `Route.ExtractApp` |
| Split install | — (Android PackageInstaller APIs) | `SplitInstallScreen`, `Route.SplitInstall` |
| APK editing | `decode_apk`, `build_apk`, `resign_apk`, `merge_apk`, `sigkill`, `zipalign`, `apk_icon_*` | `ApkScreen`, `TranslateScreen`, `ApkIconScreen` (`Route.ApkIcon`) |
| APK verification | `verify_apk` | `VerifyScreen`, `Route.Verify(path)` |
| DEX / Smali | `read_dex`, `disasm_dex`, `smali_assemble`, `dex_search`, `dex_stats`, `dex_refs`, `dex_diff`, `smali_flow`, `deobfuscate`, `dex_to_jar`, `jar_to_dex`, `decompile_java` | `DexEditorScreen` (`Route.Dex`), `CodeView`/`CodeEditor` |
| Diagnostics | `sysinfo`, `EJ_METRICS=1` | `DiagnosticsScreen`, `Route.Diagnostics` |
| Processes | `proc_list`, `proc_info`, `proc_kill` | `ProcessScreen`, `Route.Processes` |
| Terminal | `term_exec` | `TerminalScreen`, `Route.Terminal` |
| Logcat | — | `LogcatScreen`, `Route.Logcat` |
| File utilities | `hash_file`, `batch_rename`, `chmod_path`, `chown_path`, `find_duplicates`, `disk_usage`, `split_file`, `join_file` | `FileToolsScreen`, `Route.FileTools` |
| Archives | `archive_list`, `archive_extract`, `archive_create`, `gzip_compress`, `gzip_decompress` | `ArchiveScreen`, `Route.Archive` |
| FTP server | `ftp_serve` | `FtpScreen`, `Route.Ftp` |
| FTP client | `ftp_client` | `FtpClientScreen`, `Route.FtpClient` |
| APK icon | `apk_icon_list`, `apk_icon_replace` | `ApkIconScreen`, `Route.ApkIcon` |

## Feature matrix

| MT Manager area | Status | Notes and limits |
|---|---|---|
| **File manager — local storage** | **Implemented** | Dual pane, per-pane tabs (`PaneTabs`), bookmarks, hidden dot-file toggle, sort by name/date/size/type, list/grid view, thumbnails, pane swap, `Folders: N  Files: M  Disk: used/total` stats. Archive entries are browsed inside the pane. |
| **File manager — root/system partitions, mount R/W** | **Not implemented** | The drawer's **Root /** entry opens `/` as the app UID, not a privileged root mode. `/system`, `/data` and other apps' private directories are usually unreadable; there is no remount R/W, no privileged root file manager, and system partitions remain read-only. |
| **Archives — ZIP** | **Implemented** | ZIP32 list, info, extract, create, test and 4-byte alignment (`zip_*`); `archive_*` also lists and extracts ZIP by content. Deflate and stored entries. Creation is deterministic but does not preserve timestamps, permissions or ownership. |
| **Archives — TAR, TAR.GZ, GZIP** | **Implemented** | ustar/PAX/GNU long names; deterministic TAR and TAR.GZ creation; multi-member GZIP decompression with per-member CRC-32 and ISIZE validation; safe extraction with zip-slip/symlink guards. GZIP is a stream, so `archive_list` shows one synthetic `<name>.out` entry; decompress a `.tar.gz` before listing the TAR. |
| **Archives — RAR, 7Z, XZ, BZIP2, passwords/AES, ZIP64** | **Not implemented** | Deliberately out of scope under the zero-dependency rule. Encrypted ZIP entries are reported but never decrypted; ZIP64 EOCD is reported by `zip_info` but `zip_list`/`zip_test`/`zip_extract` reject it and `zip_create` cannot emit it. |
| **Archives — size caps** | **Implemented** | ZIP extraction and APK verification cap one uncompressed entry at **256 MiB**. TAR members and GZIP streams are capped at **1 GiB**, and `gzip_decompress` defaults to 1 GiB (`max_out` changes it). `zip_test` reports a 1 GiB declared-size ceiling. |
| **File utilities** | **Implemented** | Streaming MD5, SHA-1, SHA-256 and CRC-32 (`hash_file`); literal-replace batch rename with prefix/suffix that wrap the stem and keep the extension last (`a.txt` → `pre_a_x.txt`, `b.tar.gz` → `pre_b.tar_x.gz`), `%d`/`%0Nd` counter, recursive scan and dry-run plan; `chmod_path` accepts `755`, `0755` and `07777` (the CLI still parses `0644` as `0420`, so use `644`); `chown_path`; duplicate finder (size grouping then SHA-256, symlinks and hard-link repeats skipped, 200,000-candidate hard cap); apparent-size directory usage; streaming `.partNNN` split/join that never overwrites. Reading or changing another app's private files needs root. |
| **App manager** | **Partial** | Installed user and system apps with search and sort; detail tabs for info, permissions (display-only) and components; **BACKUP APKs** copies the base APK and every split into a directory; **BACKUP .APKS** writes an EJ-compatible bundle (`splits/base.apk`, `splits/*.apk`) that the built-in Split Install screen accepts. Uninstall uses the system `ACTION_DELETE` prompt; freeze/unfreeze, clear-data and force-stop run `pm`/`am` through `su`; component enable/disable needs root; signer certificate SHA-256 and subject are shown. **Limits:** the `.apks` file has no `toc.pb`, is not bundletool-signed, and Play/bundletool may reject it. No OBB handling, ABI filtering or work-profile support. |
| **Split install** | **Partial** | Accepts a directory, `.apks`, `.xapk` or `.zip`; finds one base plus its config splits, extracts archives to app cache, and streams every APK into one `PackageInstaller` session. The platform performs signer-continuity, package and split checks and shows the final prompt. **Missing:** a downgrade/rollback UI; the system installer decides based on version codes. The app does not independently verify APKS metadata or signatures. |
| **APK — decode, rebuild, sign** | **Implemented** | Native DEX→Smali, AXML and ARSC decode; Smali/AXML/ARSC rebuild; ZIP packing; zipalign; v1 and v2/v3 signing with the bundled debug key or a supplied key/cert. |
| **APK — verify** | **Partial** | ZIP CRC integrity, v1 JAR digest consistency, v2/v3/v3.1 RSA PKCS#1 signature blocks, APK content digests, certificate SHA-256/subject and SDK range. **Limits:** the v1 CMS/PKCS#7 signature is not cryptographically verified (`PARTIAL` means digest-consistent only), RSA is supported up to 2048 bits, and ZIP64/CD-gap APKs are rejected. |
| **APK — anti-split, sigkill, translation, zipalign** | **Implemented** | `merge_apk` merges a split set or `.xapk`/`.apks`/`.apkm` bundle into one signed APK; `sigkill` offers scan/stub/pkg/call/sigobj/checkapi/zipcert/const/native modes; ARSC translation edits strings in a signed APK copy; `zipalign` aligns stored entries. |
| **APK — launcher icon replacement** | **Partial** | `apk_icon_list` resolves `android:icon` through the manifest and `resources.arsc`; `apk_icon_replace` swaps every raster PNG/WebP or one chosen entry, removes old signatures and optionally signs with a supplied key. **Missing:** adaptive-icon XML and `android:roundIcon` are listed/recognized but not rewritten. |
| **APK — manifest editing** | **Partial** | The binary manifest decodes to editable XML text and re-encodes. There is no MT-style **form editor** for manifest fields. |
| **DEX / Smali — editor and analysis** | **Implemented** | Multi-dex picker and merged package tree; smali editor with save-back; search across smali/class/field/method/string/integer; string-pool tab; `dex_stats`, `dex_refs` (callers/find/callees), semantic `dex_diff`; `smali_flow` Mermaid flowcharts; R8 mapping and heuristic deobfuscation. DEX→Smali output is 113/113 byte-identical with `baksmali.jar`; Smali→DEX round-trips are stable, and earlier tests recorded a DEX layout byte-identical to `smali.jar` for the test corpus. An exact `smali.jar` byte comparison is skipped when `smali` is absent from `PATH` (as in this pass). |
| **DEX — dex2jar / jar2dex** | **Partial** | **Dex → JAR** (`Act.DEX_TO_JAR` on `.dex` files, `dex_to_jar` tool) writes JVM class files (Java 5, no StackMapTable) from a DEX image through the native smali translator; **JAR → DEX** (`Act.JAR_TO_DEX` on JARs, `jar_to_dex` tool) parses `.class` files, translates JVM bytecode to smali with an operand-stack simulation and assembles with the native smali assembler. Verified by running converted fixtures under a real JVM with `-Xverify:all` and round-tripping `dex → jar → dex → jar`. **Limits:** JVM `invokedynamic` other than `StringConcatFactory.makeConcat*` (e.g. lambdas/method references), `multianewarray` is desugared via `Array.newInstance` (supported), `jsr`/`ret` and method-handle constants are skipped (class skipped, reported in the tool result); new classes cannot be created in a `.dex` by the reader alone — class bytes are re-emitted from smali, so debug info and annotations are not carried over. |
| **DEX — Java decompile, document history/backup** | **Partial** | Native `decompile_java` CLI tool (`src/decompile/`) lifts a DEX image (or every `classes*.dex` of an APK) to a Java source tree: typed register variables, packed/sparse switches, branches/loops via a structured state machine, try/catch chains, fields, constructors, static initializers, inner/synthetic classes. Verified by compiling the output with `javac` and matching the original program output. Enums are emitted as Java `enum` types (constant order recovered from the compiler-generated `<clinit>`, synthetic members skipped). Branched constructors decompile when the `super()`/`this()` call is the first instruction. **Missing:** enum constructor arguments and enum-constant anonymous class bodies are not lifted, constructors whose `this(...)` argument is computed by a branch are stubbed, loops/ifs are emitted as a state machine rather than `if`/`for`, annotations are not lifted. The Android app exposes **Dex → Java** (`Act.DEX_TO_JAVA`, `Native.decompileJava`), writing the Java tree under `/sdcard/EJ/projects/<name>_java`. The Dex editor's **History** tab only lists recently opened classes; there is no document undo history, project backup or restore. |
| **Viewers/editors — text, hex, image, code/smali** | **Implemented** | Text viewer/editor with find, replace, go-to-line and save (the normal view loads up to 4 MiB; larger files are truncated); hex viewer; image viewer; syntax-highlighted smali/code editor and class outline. |
| **Viewers — audio/video/PDF** | **Not implemented** | No in-app players: not MT/NP features and would be Android platform code, not native C. On disk they open in system apps (`External.view` on tap, or Open with → Other apps); inside an archive only the hex view is offered. |
| **System — diagnostics** | **Implemented** | Process-only RSS, peak RSS, VM size and CPU from `/proc` plus `getrusage`; device-wide memory, swap, load, uptime and per-core CPU deltas from `/proc`. |
| **System — process manager** | **Partial** | Lists pid, ppid, uid, state, RSS, VSZ and CPU time; detail view; signal 0 probes and SIGTERM/SIGKILL. Without root, Android hides or restricts other UIDs' `/proc` entries, so some processes are missing or have `uid —`. |
| **System — terminal** | **Partial** | Real PTY shell or one-shot `term_exec`, command history and line console. Runs as the app UID by default; the **ROOT** toggle opens `/system/bin/su` through `termOpenShell`, probes it for 1.5 s and falls back to the app shell when `su` is missing or denied. No root binary is bundled. Root **file browser/mount R/W** is still not implemented. Full-screen TUIs such as `vi` and `htop` are not supported. |
| **System — logcat** | **Partial** | Live `/system/bin/logcat -v threadtime` with filters, search and export. Android 13+ may restrict logcat to the app's own logs; command stderr is shown on failure. |
| **System — FTP server** | **Partial** | Plain FTP (RFC 959 subset), PASV/EPSV/PORT, optional user/password, read-only mode, up to 8 control clients, path sandboxing. **No TLS/FTPS or encryption**; credentials and files cross the LAN in plaintext; the server lives only for the app process (CLI `ftp_serve` is additionally bounded to 1–60,000 ms). |
| **System — FTP client** | **Partial** | Native plaintext client: connect/login, `pwd`, `list`, `get`, `put`, `delete`, `rename`, `mkdir`; the Android screen also navigates directories with CWD. Passive EPSV first with PASV fallback. **Limits:** no TLS/FTPS/SFTP, no active PORT mode, no NAT traversal/relay, no recursive transfer, and local/remote paths are typed or taken from a tapped row. Downloads use a temp file and replace an existing local file; servers without `LIST` fall back to `NLST` (unknown sizes). |
| **System — network diagnostics** | **Not implemented** | No Android screen. `ping_host`, `dns_lookup`, `port_scan`, `traceroute_host`, `whois_lookup`, `curl_head` and similar are dynamic CLI skills (`skills/*.json`). |
| **Cloud / SMB / WebDAV / Google Drive** | **Not implemented** | FTP client/server over the LAN is the only network file access. There are no cloud accounts, SMB, WebDAV or Drive integrations. |
| **Themes / customization** | **Not implemented** | The app uses the fixed `EjDark` Compose theme. There is no theme picker, accent editor or layout customization. |

## Verified in this pass

- `./agent-ej tools` lists all **21** MT-parity tools referenced in
  [CLI_TOOLS_GUIDE.md](CLI_TOOLS_GUIDE.md), including `ftp_client`.
- `./tests/run_all.sh` discovered **39 tests: 38 pass, 0 fail, 1 skip**
  (`test_debug_inflate.sh`, the opt-in tracer); wall 84.820 s, peak RSS
  420,840 KB.
- The `archive_*`, `gzip_*`, `hash_file`, `batch_rename`, `chmod_path`,
  `chown_path`, `find_duplicates`, `disk_usage`, `split_file`, `join_file`,
  `proc_*`, `term_exec`, `ftp_serve` and `ftp_client` examples in
  [CLI_TOOLS_GUIDE.md](CLI_TOOLS_GUIDE.md) were run against scratch files.
  `ftp_client` was exercised against the native `ftp_serve` on
  `127.0.0.1`: pwd, list, mkdir, put, get, rename and delete all succeeded.
- `chmod_path` accepted `755`, `0755` and `07777`; `0644` still produced
  `0420` through the CLI, confirming the documented caveat. `batch_rename`
  kept extensions last (`a.txt` → `pre_a_x.txt`, `b.tar.gz` → `pre_b.tar_x.gz`).
- `apk_icon_replace` replaced two raster density icons in an `aapt2` fixture;
  the installed debug APK uses adaptive XML and was correctly rejected with
  "no replaceable raster launcher icon".
- The current debug APK (**14,600,601 bytes**) verifies with `apksigner` **v2
  true**, installs over adb and launches `MainActivity` (`am start -W`
  returned `Status: ok`).

## Emulator verification (2026-11-29)

Full-screen screenshots were captured and checked for:

- **App manager** — app list and detail/backup actions
- **Processes** — live `/proc` list
- **Terminal** — PTY session, verified with `id`
- **File tools** — hash/rename panels
- **Archive** — archive list and tools
- **FTP server** — server settings/status
- **Diagnostics** — process and device metrics
- **Drawer and per-pane tabs**

**Not individually screenshot-verified:** FTP client, APK icon, Split install
and Logcat layouts. They compile into the APK and are reachable, but their
visual state was not captured in this round.

The screenshots include the current 14.6 MB rebuild. The ROOT toggle and
BACKUP .APKS control were not exercised in a screenshot; root `su` is not
available on the emulator.

## Not verified at runtime, or explicitly absent

- App-manager root actions (freeze/unfreeze, clear-data, force-stop, component
  enable/disable), split-install completion through the system prompt, and
  logcat's Android 13+ restriction were not exercised on a rooted device in
  this pass.
- The terminal's `su` path was code-reviewed but a successful root prompt was
  not exercised on a rooted device; a missing/denied `su` falls back to the app
  shell. Root file browsing and mount R/W remain absent.
- `chown_path` against files owned by another UID, and reading other apps'
  private data, require root and were not tested.
- `smali.jar` byte comparison was skipped because `smali` is not installed;
  `baksmali` semantic round-trip tests passed.
- RAR/7Z/XZ/BZIP2, password/AES ZIP, ZIP64 and adaptive/round icon rewriting
  are not implemented, so there is no passing runtime claim for them.
- Cloud/SMB/WebDAV/Google Drive and full-screen terminal TUIs remain absent.
