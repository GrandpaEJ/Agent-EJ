# Native RE Tools, Verification & Resource Measurement

This document covers the native analysis tools added on top of the APK/Smali
pipeline: the read-only ELF analyzer, the APK signature verifier, DEX
statistics/cross-reference/diff queries, safe ZIP operations, and the
process/device CPU-RAM measurement modules. It also records the current
hardening state and the known gaps, so it does not claim more than the code
does.

The source registry is authoritative:

- `src/tools/tool_exec_ext.c` — dispatch table for the extension tools.
- `src/tools/tool_schema_extra.c` — LLM/CLI schema entries for the same tools
  (`apk_verify` is a dispatch alias and has no separate schema entry).
- `src/tools/tool_dispatch.c` — `tools_execute()` wraps every call with the
  optional `EJ_METRICS` measurement.

If `./agent-ej tools` does not list a name below, the binary is older than the
source tree; rebuild with `make` first. The names are registered by
`tool_exec_ext.c`; a binary built before that file existed cannot run them.

---

## 1. Native ELF analyzer

Four CLI tools read an ELF file directly, or an entry inside an APK/ZIP. They
are read-only: there is no ELF writer, patcher or disassembler here.

| Tool | Input | Purpose |
|---|---|---|
| `elf_info` | `path=` or `apk=` + `entry=` | Header, sections, segments, symbols count, `DT_NEEDED`, soname and hardening flags |
| `elf_symbols` | same | Symbol table rows, with optional filters |
| `elf_needed` | same | `DT_NEEDED` libraries and `DT_SONAME` |
| `elf_strings` | same | Printable strings with file offsets; raw byte scan |

```bash
# A file on disk
./agent-ej tool elf_info path="/data/app/lib/arm64-v8a/libfoo.so"

# A library inside an APK or ZIP
./agent-ej tool elf_info apk="app.apk" entry="lib/arm64-v8a/libfoo.so"

# Filtered symbols
./agent-ej tool elf_symbols path="libfoo.so" bind=GLOBAL type=FUNC name=JNI limit=100

# Dependencies and strings
./agent-ej tool elf_needed path="libfoo.so"
./agent-ej tool elf_strings path="libfoo.so" min=8 filter="https" limit=200
```

`path=` with `entry=` treats the path as the archive. `apk=` and `entry=` are
the explicit form; a plain `path=` without `entry=` is the file form. An empty
entry or a directory entry is rejected.

### 1.1 Output fields

`elf_info` returns:

| Field | Meaning |
|---|---|
| `status` | `0` on success, `1` with `error` on failure |
| `path`, `entry` | Source path and archive entry (`""` for a plain file) |
| `class` | `32` or `64` |
| `endian` | `little` or `big` |
| `type` | `NONE`, `REL`, `EXEC`, `DYN`, `CORE` or `unknown` |
| `machine` | `x86`, `x86-64`, `ARM`, `AArch64`, `RISC-V`, `MIPS`, `PowerPC`, `LoongArch`, etc. |
| `entry_addr` | Entry point as a `0x...` string |
| `sections`, `segments`, `symbols` | Total counts in the parsed tables |
| `needed` | Array of `DT_NEEDED` names |
| `soname` | `DT_SONAME`, or `""` |
| `security` | Space-separated flags (see below) |
| `report` | Multi-line human report |
| `section_list` | Up to 512 section objects with `idx`, `name`, `type`, `addr`, `offset`, `size`, `flags` |

`elf_symbols` returns `status`, `count` (rows emitted), `total` (matching rows
before the limit) and `symbols`, an array of tab-separated strings:

```text
BIND<TAB>TYPE<TAB>0xVALUE<TAB>SIZE<TAB>NAME
```

`bind` filters are `LOCAL`, `GLOBAL`, `WEAK`, `UNIQUE`/`GNU_UNIQUE`; `type`
filters are `NOTYPE`, `OBJECT`, `FUNC`/`FUNCTION`, `SECTION`, `FILE`,
`COMMON`, `TLS`, `IFUNC`/`GNU_IFUNC`. Filters are case-insensitive; the `name`
filter is a case-sensitive substring match. `count < total` means the limit
truncated the result.

`elf_needed` returns `status`, `soname`, `needed`, `count` and `truncated` when
more than 4096 libraries are present. `elf_strings` returns `status`, `count`
and `strings`, where each item is:

```json
{"offset": "0x1234", "text": "printable string"}
```

There is no `truncated` field for `elf_strings`; compare `count` with the
requested limit.

### 1.2 Caps and limits

| Item | Limit |
|---|---|
| `elf_info.section_list` | 512 sections (silent truncation) |
| `elf_info.needed` / `elf_needed.needed` | 4096 libraries |
| `elf_info.report` libraries | 256, then `libs-truncated` |
| `elf_symbols.limit` | 1–50000, default 2000 |
| `elf_strings.min` | 2–256, default 4 |
| `elf_strings.limit` | 1–50000, default 5000 |
| Section/symbol names in JSON | Sanitised to printable ASCII; controls become `?` |

The core parser itself is zero-copy and keeps no metadata arrays. It supports
ELF32/ELF64, little- and big-endian, and files with no section header table.
Symbols are read from `.dynsym` first, then `.symtab`; both are skipped when
malformed.

`elf_strings` is deliberately not an ELF parser: it scans any non-empty regular
file or archive entry for printable ASCII (`0x20`–`0x7e`) runs, removes
duplicates and skips whitespace-only runs. It therefore also works on a DEX or
an arbitrary binary entry; the other three tools require a parseable ELF.

### 1.3 Security flags

`security` is built from program headers, `.dynamic` and symbols:

| Flag | Meaning |
|---|---|
| `NX` | `PT_GNU_STACK` exists and is not executable |
| `PIE` | `ET_DYN` with `PT_INTERP` or `DF_1_PIE` |
| `RELRO` | `PT_GNU_RELRO` exists |
| `BIND_NOW` | `DT_BIND_NOW`, `DF_BIND_NOW` or `DF_1_NOW` |
| `CANARY` | A symbol named `__stack_chk_fail` exists |
| `FORTIFY` | A `__..._chk` symbol exists |
| `RPATH` | `DT_RPATH` or `DT_RUNPATH` exists |

These are observations from the ELF metadata, not proof that every code path
is protected.

### 1.4 Android `ElfScreen`

`android/app/src/main/java/org/agentej/android/ui/ElfScreen.kt` provides the
`Route.Elf(Target)` screen. It is reached by tapping a file whose extension is
`.so`, `.elf` or `.o`, or through "Open with" / the archive entry menu.

The screen has four tabs:

- **Info** — the native multi-line report.
- **Sections** — `elfSections` rows (`idx`, name, type, address, offset, size,
  flags).
- **Symbols** — `elfSymbols` with a client-side filter. It requests up to
  20,000 symbols and renders at most 2,000 rows; the header reports
  `shown / filtered / loaded` and whether the load hit the 20,000 cap.
- **Needed** — `elfNeeded` names.

The JNI layer sanitises C0 control bytes in names/lines so a hostile ELF cannot
forge table columns. `elfReport` returns `""` when the input does not parse;
`elfSections`/`elfSymbols`/`elfNeeded` return `null` for an unreadable input.
JNI `elfSymbols` defaults to 5,000 rows and caps at 100,000; `elfNeeded` caps
at 4,096. These limits are independent of the CLI caps above.

---

## 2. APK signature verifier

```bash
./agent-ej tool verify_apk path="app.apk"
./agent-ej tool apk_verify path="app.apk"     # dispatch alias
```

`verify_apk` is the schema name; `apk_verify` is accepted by the dispatch table
but is not a separate LLM schema entry. The tool only accepts `path=`; it does
not verify an APK entry.

The command reads the whole APK read-only and returns one JSON object:

```json
{
  "status": 0,
  "v1": 1, "v2": 1, "v3": 1, "v31": -1,
  "zip_ok": 1, "cert_count": 1,
  "cert_sha256": "…64 lowercase hex…",
  "cert_subject": "CN=…, O=…",
  "min_sdk": 24, "max_sdk": 2147483647,
  "error": ""
}
```

`status: 0` means the file was readable and the checks ran. It does **not**
mean every signature scheme passed: inspect `v1`/`v2`/`v3`/`v31`/`zip_ok`.
`status: 1` means the tool could not read the APK; `error` explains why. The
CLI maps a nonzero `status` to exit status 1, so a readable but unsigned or
tampered APK still exits 0.

### 2.1 Verdict fields

| Field | `1` | `0` | `-1` |
|---|---|---|---|
| `v1` | JAR digests are internally consistent | No v1 signature, or a digest mismatch | Malformed v1 signature files |
| `v2` | v2 signing block verified | Present but failed / unsupported algorithm | v2 block absent |
| `v3` | v3 signing block verified | Present but failed / unsupported algorithm | v3 block absent |
| `v31` (v3.1) | v3.1 signing block verified | Present but failed / unsupported algorithm | v3.1 block absent |
| `zip_ok` | Every entry's CRC, sizes, local header and name agree | A structural ZIP problem | Never used |

`cert_sha256`, `cert_subject` and `cert_count` come from the first verified
signer, strongest scheme first (v3.1, then v3, then v2). `cert_sha256` is the
SHA-256 of the first certificate DER (not a trust-chain check).
`cert_subject` is best-effort and only prints `CN=` and `O=`. `min_sdk` and
`max_sdk` come from the v3/v3.1 signed-data SDK range; they remain `0` when
only v2 is present or the range is unknown.

### 2.2 Cryptographic vs structural checks

| Check | Cryptographically verified? | Notes |
|---|---|---|
| v2/v3/v3.1 signature over signed data | **Yes** | RSA PKCS#1 v1.5; algorithms `0x0103` (SHA-256) and `0x0104` (SHA-512) |
| APK content digest | **Yes** | 1 MiB chunks, SHA-256 or SHA-512, compared with signed data |
| Signer key binding | **Yes** | Signer `SubjectPublicKeyInfo` must be byte-identical to the certificate SPKI |
| Certificate identity | No | `cert_sha256` is a digest only; no chain, trust anchor, validity date or revocation check |
| v1 `MANIFEST.MF` entry digests | No signature check | SHA-1/SHA-256 digests are compared with actual entry bytes |
| v1 `.SF` whole-manifest digest | No signature check | `.SF` digest is compared with `MANIFEST.MF` |
| v1 PKCS#7/CMS in `.RSA`/`.DSA`/`.EC` | **Not verified** | A consistent digest set can still report `v1: 1` |
| ZIP integrity | Structural | Duplicate names, encryption, methods other than stored/deflate, local headers, CRC and sizes |
| Certificate chains/expiry/revocation | **Not checked** | This is not a replacement for `apksigner` policy decisions |

The supported asymmetric path is deliberately narrow: RSA keys up to 2048
bits, PKCS#1 v1.5 only. RSA-PSS, ECDSA, DSA and verity algorithms make the
affected scheme verdict `0` (present but unverifiable), never a false `1`.
ZIP64 APKs and gaps between the central directory and EOCD are rejected.

### 2.3 `apksigner` cross-check

For a second opinion:

```bash
apksigner verify --verbose --print-certs app.apk
```

Compare its `Verified using v1/v2/v3` lines with `v1`/`v2`/`v3`, and its
certificate SHA-256 with `cert_sha256`. `apksigner` performs additional policy
checks (SDK range, source stamp, certificate validity) that this verifier
intentionally does not. A `v1: 1` here is not a claim that the v1 CMS
signature is valid.

### 2.4 Android `VerifyScreen`

`VerifyScreen` (`Route.Verify(path)`, reached from an APK's **Verify
signature** action) calls `Native.verifyApk(path)`. The JNI wrapper calls
`apk_verify_file()` and returns a JSON object with an added `"rc":0`, or
`-1<TAB>detail` on an unreadable file.

The screen computes its banner from the raw verdicts, not from a single
boolean:

| Banner | Condition |
|---|---|
| `VERIFIED` | At least one of v2/v3/v3.1 passed **and** `zip_ok == 1` |
| `PARTIAL` | Only v1 is consistent (`v1 == 1`) and `zip_ok == 1`; the banner explicitly says the CMS signature is not verified |
| `NOT VERIFIED` | Anything else, including absent schemes or ZIP failure |

It also shows the v1/v2/v3/v3.1 scheme rows, ZIP integrity, certificate
SHA-256/subject (when a signer was verified), the v3/v3.1 SDK range, and a
limits footnote. This screen is not a certificate-policy or trust check; use
`apksigner` for that.

---

## 3. DEX analysis

`dex_stats`, `dex_refs` and `dex_diff` operate on a plain `.dex` or an APK
entry. Input selection:

- `path="classes.dex"` — a plain DEX.
- `path="app.apk"` or `apk="app.apk"` — an APK; without `entry=` the tool
  prefers `classes.dex`, then the first root `classesN.dex`.
- `entry="classes2.dex"` — an exact entry inside the archive.

The tool reads the entry into memory. The cap is **256 MiB per DEX image**.
The analysis API validates the header/tables/class data before calling the
legacy parser; malformed images are rejected with an error object instead of
being walked blindly.

### 3.1 `dex_stats`

```bash
./agent-ej tool dex_stats path="classes.dex"
./agent-ej tool dex_stats apk="app.apk" entry="classes2.dex"
```

One pass over the image returns:

| Field | Meaning |
|---|---|
| `classes`, `methods`, `fields`, `strings`, `types`, `protos` | Table counts |
| `code_items` | Methods with a `code_item` |
| `instructions` | 16-bit code units |
| `try_blocks`, `catch_handlers` | Try/catch tables |
| `refs_method`, `refs_field`, `refs_type`, `refs_string` | Instruction reference counts |
| `native_methods`, `abstract_methods`, `synchronized_methods` | Access-flag counts |
| `largest_class_methods`, `largest_class` | Largest class by direct+virtual method count (descriptor truncated to 255 bytes) |

### 3.2 `dex_refs`

```bash
# Call sites of an exact method
./agent-ej tool dex_refs apk="app.apk" \
  method="Lcom/example/Foo;->add(II)I" limit=50

# Methods whose signature contains a substring (case-sensitive)
./agent-ej tool dex_refs path="classes.dex" find="Foo;->" limit=20

# Methods defined by a class and their callees
./agent-ej tool dex_refs path="classes.dex" class="Lcom/example/Foo;" limit=100
```

Exactly one mode is used, in this order: `method`, `find` (alias `query`),
`class`. `limit` is clamped by the core to 1–1000 and defaults to 100.

| Mode | Output |
|---|---|
| `method=` | `{"method": "...", "count": N, "callers": ["..."]}` |
| `find=` / `query=` | `{"query": "...", "methods": ["..."]}` |
| `class=` | `{"class": "...", "methods": [{"method": "...", "callees": ["..."]}]}` |

`method=` matches a full signature, or the part after `->` when the query has
no `->`. `count` is the number of `invoke-*` call sites; `callers` is the list
of distinct caller method signatures in scan order. `find` is a case-sensitive
substring over full method signatures. `class` must be a class descriptor;
callees are distinct method references in the class's methods, bounded by the
remaining `limit` budget.

Each query rescans the instruction stream: this is **O(total code units) per
query**, with no prebuilt cross-reference index. That is deliberate for bounded
RAM, but repeated queries over a large DEX are not cheap.

### 3.3 `dex_diff`

```bash
./agent-ej tool dex_diff path="old.apk" path_b="new.apk"
./agent-ej tool dex_diff path="old.dex" path_b="new.dex"
```

The second input can also be passed as `other=` or `b=`. `entry=` and
`entry_b=` select the DEX inside each archive. The output is semantic, not a
textual smali diff:

```json
{
  "examples_limit": 50,
  "classes": {"added": 0, "added_examples": [], "removed": 0, "removed_examples": []},
  "methods": {
    "added": 0, "added_examples": [],
    "removed": 0, "removed_examples": [],
    "changed": 0, "changed_examples": []
  },
  "fields": {"added": 0, "added_examples": [], "removed": 0, "removed_examples": []}
}
```

- Classes are compared by descriptor, not by DEX type index.
- Methods/fields are compared by full signature.
- `changed` means the code item's body hash differs. The hash covers the
  instruction words and try array, normalizes method/field/type/string operands
  to their referenced text (so table reordering alone does not mark a method
  changed), and **ignores debug info**.
- Counts are exact; each category carries at most 50 examples.
- When a whole class is added or removed, its methods and fields are included
  in the corresponding member lists.

### 3.4 Android `dexStats` / `dexRefs` / `dexDiff`

`Native.dexStats(path, entry)`, `Native.dexRefs(path, entry, mode, query,
limit)` and `Native.dexDiff(pathA, entryA, pathB, entryB)` call the same core.
`dexRefs` modes are exactly `"callers"`, `"find"` and `"callees"`; it returns
the JSON array directly (not the CLI's wrapper object). Fatal failures use
`-1<TAB>detail`. These are JNI surfaces only at present; no Compose screen
consumes them in this checkout.

**Fixed — `dex_refs` input lifetime.** The CLI wrapper previously freed the
DEX image immediately after `dex_refs_open()`, while the refs context kept
reading code items from it (use-after-free on 10+ classes and real APKs).
`execute_dex_refs()` now frees the image only after `dex_refs_close()`. A
12-class fixture exercises callers/find/callees through the CLI wrapper under
ASan/UBSan in `tests/test_dex_analysis.sh`, and
`./agent-ej tool dex_refs path=<12-class.dex> find=greet` returns valid JSON.
`dex_stats` and `dex_diff` were unaffected.

---

## 4. ZIP tools

| Tool | Purpose |
|---|---|
| `zip_list` | Every entry with size, compressed size, method, CRC-32 and directory flag |
| `zip_info` | Totals, ratio, EOCD/central-directory layout, duplicates, encryption, unsafe paths, ZIP64 flag |
| `zip_extract` | Write safe entries to a directory, optionally one entry or with leading components stripped |
| `zip_create` | Create an archive from a directory tree in deterministic sorted order |
| `zip_test` | Decode every entry and verify CRC, sizes and method |

```bash
./agent-ej tool zip_list path="app.apk"
./agent-ej tool zip_info path="app.apk"
./agent-ej tool zip_extract path="app.apk" out="/tmp/app_unpacked"
./agent-ej tool zip_extract path="app.apk" out="/tmp/one" entry="classes.dex" overwrite=1
./agent-ej tool zip_create dir="/tmp/tree" out="/tmp/out.zip" compress=1 align=4
./agent-ej tool zip_test path="app.apk"
```

`zip_create` parameters: `dir=`, `out=`, `compress=` (default 1) and `align=`
(0–4096, default 0). It refuses to write the archive inside the input
directory. `zip_extract` parameters: `path=`, `out=`, optional `entry=`,
`strip=` and `overwrite=`. `strip` removes leading path components; `entry`
extracts exactly one name.

### 4.1 Output shape and exit status

| Tool | Success fields | Error fields |
|---|---|---|
| `zip_list` | `path`, `count`, `entries` | `error`, `rc:-1` |
| `zip_info` | `path`, `count`, totals, `ratio`, offsets, `comment`, `duplicates`, `zip64`, `encrypted`, `unsafe_paths`, `dirs`, `rc:0` | `error`, `rc:-1` |
| `zip_extract` | `rc:0`, `path`, `out`, `files`, `skipped`, `bytes`, `dirs`, `unsafe` | `error`, `rc:-1` |
| `zip_create` | `rc:0`, `dir`, `out`, `files`, `skipped`, `bytes`, `compress`, `align` | `error`, `rc:-1` |
| `zip_test` | `rc:0`, `path`, `count`, `ok`, `bad_count`, `bad` | `rc:1` with bad entries; `error`/`rc:-1` on a fatal archive error |

The CLI maps a numeric `status` to its exit code, not `rc`. `zip_test` on a
corrupt archive therefore prints `rc:1` but exits 0; parse the JSON. The same
applies to `zip_list`/`zip_extract`/`zip_create` errors.

### 4.2 Safety and limits

- **Zip-slip / absolute paths / drive letters / backslashes**: rejected by
  `zip_name_unsafe()` and the component-wise path join. No extraction outside
  `out`.
- **Symlinks**: entries whose external attributes mark `S_IFLNK` are skipped;
  no symlink is created.
- **Directories and collisions**: directories are created with mode `0700`,
  files with `0600`; existing files are skipped unless `overwrite=1`.
- **Duplicate names**: `zip_info` reports them; extraction processes the first
  occurrence unless overwrite is enabled. `apk_verify` treats duplicates as a
  ZIP-integrity failure.
- **ZIP bombs**: a declared uncompressed size over **1 GiB** is refused or
  skipped by the ZIP tools. The inflater itself also has a **256 MiB default
  output ceiling** (`ZIP_INFLATE_DEFAULT_MAX`), so a stream that expands past
  that without a matching declared size fails to decode.
- **ZIP64**: not supported for reading entries or creating archives.
  `zip_info` can report the ZIP64 sentinel; `zip_list`, `zip_test` and
  `zip_extract` reject it. `zip_create` writes ZIP32 only, so >4 GiB data,
  >65,535 entries or >4 GiB central directories cannot be represented.
- **Deterministic creation**: `scandir()` with name ordering; entries are
  added sorted, timestamps are zero, symlinks/non-regular files are skipped,
  and repeated runs produce identical bytes for the same tree.
- **Alignment**: `align=` pads **stored** entries only. Deflated entries are
  written with no padding; a small file that deflate does not shrink may also
  fall back to stored. `zip_create` does not create explicit directory entries
  and does not preserve timestamps, permissions or ownership.

---

## 5. CPU and RAM tracking

There are two different measurements. Do not mix them:

| Layer | API / tool | Scope |
|---|---|---|
| Process | `include/metrics.h`, `EJ_METRICS=1`, Android `metricsRead` | This process only: RSS, peak RSS, VM size, user/system CPU, monotonic sample time |
| Device | `include/sysinfo.h`, `sysinfo` tool, Android `sysinfoRead` | Host/device `/proc`: memory, swap, load, uptime, aggregate and per-core CPU |

### 5.1 Process metrics

`ej_metrics_read()` uses `getrusage(RUSAGE_SELF)`, `/proc/self/statm`,
`/proc/self/status` and `CLOCK_MONOTONIC`. It allocates nothing and has no
global mutable state. `/proc` being unavailable is not fatal: the affected
fields stay 0 as long as `getrusage` or the monotonic clock worked.

JSON shape:

```json
{"pid":1234,"threads":4,"rss_kb":2048,"peak_rss_kb":4096,"vm_kb":8192,
 "cpu_user_ms":12,"cpu_sys_ms":3,"wall_ms":987654}
```

| Field | Meaning |
|---|---|
| `pid` | Current process ID |
| `threads` | `/proc/self/status` `Threads:`; 0 if unknown |
| `rss_kb` | Current resident set size, KiB |
| `peak_rss_kb` | `ru_maxrss` high-water mark, normalized to KiB (Linux already KiB; Apple/FreeBSD divided by 1024) |
| `vm_kb` | Virtual size, KiB |
| `cpu_user_ms`, `cpu_sys_ms` | Cumulative process CPU time, milliseconds |
| `wall_ms` | `CLOCK_MONOTONIC` milliseconds since boot — a sample position, not elapsed time |

`peak_rss_kb` is a process-lifetime high-water mark. `getrusage(RUSAGE_SELF)`
does not include children, so a tool that spawns `run_command` does not fold
the child's RSS/CPU into this snapshot.

`ej_metrics_diff()` computes elapsed wall/CPU and signed RSS delta; counters
saturate instead of wrapping. `ej_metrics_scope_begin/end()` are the
convenience wrapper used by the dispatcher. `ej_metrics_format_json()` follows
`snprintf()` semantics: the return value is the needed length even when the
buffer is truncated.

### 5.2 `EJ_METRICS=1` per-tool log

`tools_execute()` (not an individual `execute_*` function) measures every tool
call. `EJ_METRICS` enables one log line when it is **set, non-empty, and not
exactly `0`**:

```bash
EJ_METRICS=1 ./agent-ej tool elf_info path="libfoo.so" >/dev/null
tail -1 agent-ej.log
```

The line is appended to `agent-ej.log` in the current directory by
`log_info()`:

```text
{"time":"…","level":"INFO","event":"tool_metrics","details":"{\"tool\":\"elf_info\",\"wall_ms\":1,\"cpu_ms\":0,\"rss_kb\":1234,\"peak_rss_kb\":1500,\"rss_delta_kb\":0}"}
```

`details` is a **JSON string inside the outer JSON object**, not a nested
object. Parse the outer object, then parse `details` as JSON to read the
fields. The tool name is sanitised to printable ASCII and quotes/backslashes
are replaced with `_`. `rss_delta_kb` is end minus start and may be negative.
Unset, empty and `EJ_METRICS=0` disable the line; any other value (including
`false`) enables it. The CLI `tools` listing itself is not a tool call and is
not logged this way.

### 5.3 Device `sysinfo`

`sysinfo_read()` reads `/proc/meminfo`, `/proc/stat`, `/proc/loadavg` and
`/proc/uptime`. Missing files only zero their fields; the call succeeds when
at least meminfo or stat was usable. `EJ_SYSINFO_MAX_CPU` is 32; the online CPU
count is capped there.

```bash
./agent-ej tool sysinfo
./agent-ej tool sysinfo interval_ms=500 cores=1
```

Parameters: `interval_ms` is clamped to 0–2000 (default 200); `cores` accepts
`true`/`false`, `1`/`0` or `"true"`/`"1"`. With `interval_ms > 0`, the tool
samples aggregate CPU before and after a sleep and replaces `cpu.pct` with the
measured interval value. With `interval_ms=0`, no sleep is taken and the
reported values describe cumulative-since-boot counters.

JSON shape from `sysinfo_format_json()`:

```json
{"mem_total_kb":…,"mem_free_kb":…,"mem_available_kb":…,"buffers_kb":…,
 "cached_kb":…,"swap_total_kb":…,"swap_free_kb":…,
 "load1":0.12,"load5":0.34,"load15":0.56,
 "cpu":{"user_ms":…,"sys_ms":…,"idle_ms":…,"total_ms":…,
        "busy_ms":…,"pct":7},
 "uptime_s":…,"ncpu":8}
```

The tool also adds `status:0`; with `cores=1` it adds a `cores` array of
length `ncpu`. Missing per-core values are clamped to `0` in the tool output;
the C API `sysinfo_cpu_cores_percent()` returns `-1` for an invalid delta.
`nice`, `iowait`, `irq`, `softirq` and `steal` are stored in
`ej_cpu_times` but are **not** included in the JSON; `pct` uses
`busy = total - idle - iowait`.

### 5.4 Measuring from the shell

```bash
# Per-process max RSS and CPU, GNU time
/usr/bin/time -v ./agent-ej tool smali_assemble src_dir=/tmp/smali out_dex=/tmp/out.dex

# Compact machine-friendly line
/usr/bin/time -f 'max_rss_kb=%M user_s=%U sys_s=%S' \
  ./agent-ej tool elf_info path="libfoo.so" >/dev/null

# BusyBox time (when GNU time is unavailable)
busybox time -f '%M %U %S' ./agent-ej tool dex_stats path="classes.dex" >/dev/null
```

GNU `time -v` reports `Maximum resident set size (kbytes)`. This is the child
process's high-water mark, not the agent's internal `EJ_METRICS` line. Use
both when you need to separate the tool call from the whole process.

The test harness has its own metrics:

```bash
./tests/run_all.sh --json /tmp/ej-tests.json
```

It records wall time always and, when a GNU-compatible `time(1)` exists, max
RSS and user/system CPU per test. `--no-metrics` disables the `time(1)`
wrapper; wall time is still measured. The JSON fields are documented in
`tests/README.md`:

```json
{"total":2,"pass":1,"fail":1,"skip":0,"wall_s":1.234,"peak_rss_kb":2924,
 "tests":[{"name":"tests/test_a.sh","status":"pass","wall_ms":120,
           "rss_kb":2924,"detail":""}]}
```

### 5.5 Android Diagnostics

`DiagnosticsScreen` (drawer → **Diagnostics**, route `Route.Diagnostics`) polls
`Native.metricsRead()` once per second. It shows this app process's PID,
thread count, current RSS, peak RSS, virtual memory, user/system/total CPU and
`CPU / wall` since the screen opened. It is explicitly **process-only**, not
device-wide CPU/RAM.

`Native.sysinfoRead()` exposes the device-wide `/proc` snapshot as JSON (or
`-1<TAB>detail`), but no Compose screen consumes it in this checkout. The
upstream `sysinfo` CLI tool is the complete device view.

---

## 6. Memory primitives

### 6.1 Arena (`include/arena.h`, `src/core/arena.c`)

A bump allocator for short-lived bulk allocations:

- Default block size is **64 KiB** (`arena_new(0)`).
- Allocations are 16-byte aligned by default; `arena_alloc_aligned()` accepts
  any power-of-two alignment. Zero-length requests return a unique non-NULL
  pointer.
- `arena_mark()` / `arena_reset()` rewind to a byte offset. Blocks added after
  the mark are freed and the previously active block is reused. Pointers
  allocated after the mark become invalid. A mark greater than `arena_used()`
  is ignored; marks belong to one arena.
- `arena_tls()` lazily creates a per-thread 64 KiB arena; `arena_tls_release()`
  must be called by that thread. There is no automatic destructor.
- There is no per-allocation free. Free the arena with `arena_free()`.

**Adoption is partial.** The arena API and its lifecycle tests exist, but the
production parsers and tool paths do not use the arena yet. Do not describe it
as the allocator for DEX/APK parsing in this checkout.

### 6.2 File mapping (`include/mmap_file.h`, `src/core/mmap_file.c`)

`ej_map_open()` maps a regular file read-only with `MAP_PRIVATE`, closes the
file descriptor before returning and leaves `fd = -1`. Empty files return `0`
with `data = NULL, size = 0`; errors return `-1` with `errno`. `ej_map_close()`
is idempotent and never frees the caller's buffer. `ej_map_advise_sequential()`
and `ej_map_advise_random()` are best-effort `posix_madvise()` hints.

**Current adoption:**

- ELF CLI tools (`tool_elf_util.c`) and the JNI ELF/dex-analysis paths use
  `ej_map_open()` for plain files.
- The APK verifier uses a direct `mmap()` in `format_apk_verify.c`.
- Archive entries still come from ZIP extraction (heap), because a ZIP entry is
  not a standalone file.
- The legacy ZIP/DEX parsers generally load via `zip_open()`/`fread`, not
  through `ej_map_open()`.

The zero-copy parsing rule applies to the ELF parser, which stores pointers
into the input buffer and allocates only its small context. Do not assume every
new parser is mmap-backed.

---

## 7. Hardening and fuzzing

### 7.1 Inflater

The hand-written RFC 1951 inflater (`src/formats/zip/format_zip_inflate.c`) has
been hardened with:

- Rejection of reserved block type 3.
- Stored-block `LEN`/`NLEN` validation and input-bound checks.
- Output growth capped at `max_out` (no unbounded realloc growth).
- LZ77 distance validation against bytes already produced.
- Rejection of over-subscribed/invalid Huffman code lengths and out-of-table
  canonical codes.
- Bounds-checked repeat lengths; a repeat-16 with no previous length fails.
- Correct fixed-Huffman literal table construction and reuse of the
  code-length table as the distance table to keep stack use bounded.

Caps:

| Constant / path | Limit |
|---|---|
| `ZIP_INFLATE_DEFAULT_MAX` | 256 MiB for `zip_inflate()` (compile-time override) |
| `zip_inflate_capped()` | caller-supplied `max_out`; used by legacy `zip_extract_entry()` with the declared uncompressed size |
| `ZIP_MAX_UNCOMPRESSED` | 1 GiB: ZIP tools refuse/skip entries whose declared size exceeds this |
| `apk_verify` entry extraction | uses `zip_inflate()`'s 256 MiB default |

A stream with trailing compressed bytes after the final deflate block is not
rejected by `zip_inflate()`; CRC/size checks still cover the decoded bytes.

### 7.2 Fuzz harnesses

| Command | What it exercises | Observed result on this checkout |
|---|---|---|
| `./tests/test_inflate_fuzz.sh 500` | Random/mutated deflate streams + limit cases under ASan/UBSan | Pass: 500 iterations, 4,018 decodes, no crash |
| `./tests/test_inflate_limits.sh` | Malformed corpus, output caps, 64 MiB bomb, ZIP declared-size liar | Pass: bomb rejected at 1 MiB cap; lying ZIP entries rejected; peak RSS 1,684 KB |
| `./tests/test_zip_tools.sh` | create/list/info/test/extract, zip-slip, symlinks, duplicates, CRC/size corruption, 1 GiB refusal, 12k entries | Pass: all assertions |
| `./tests/test_elf.sh`, `./tests/test_elf_tools.sh` | ELF parser and tool wrappers, plain + ASan/UBSan | Pass |
| `./tests/test_apk_verify.sh` | RSA/cert/SHA-512/CRC/ZIP unit vectors; signed APK v1/v2/v3; tamper/truncation negatives; hand-built SHA-512 v2/v3.1 | Pass: 15 checks |
| `./tests/test_dex_analysis.sh` | `dex_stats`/`dex_refs`/`dex_diff` on small real/malformed inputs, plus a 12-class CLI-wrapper lifetime regression under ASan/UBSan | Pass |
| `./tests/test_axml_arsc_fuzz.sh` | 500 AXML + 500 ARSC mutations, AXML truncation sweep, optional real seeds, known repros | **Pass**: 18 checks, 0 failed; all six known repros clean |
| `./tests/test_dex_fuzz.sh` | 500-iteration DEX campaigns (two seeds), seven known repros, corpus, optional `FUZZ_DEX` | **Pass**: 500 + 500 iterations, 0 crashes, 0 hangs; 7/7 regression repros cleanly rejected; corpus run clean |

The AXML and ARSC fuzzers pass after the bounds fixes (string-pool offset
tables, package/header sizes and the ARSC model loader are checked before
dereference). The DEX campaigns are also green: seed 1 completed 500
iterations with `parse_ok=191`, `stats_ok=191`, `refs_ok=191`, `diff_ok=6`,
and seed 2 completed 500 with `173/173/173/4`; both reported `crashes=0
hangs=0`. The seven bundled regression images (`string_ids-null`,
`class-defs-oom`, `type-ids-oob`, `method-ids-oob`, `field-ids-oob`,
`class-defs-oob`, `class-data-uleb`) are rejected by the parser guards.

These fuzzers exercise the core APIs with the input buffer alive for the whole
query. The separate `dex_refs` CLI wrapper lifetime is covered by the
12-class ASan/UBSan regression in `test_dex_analysis.sh` (see §3.4); the
benchmark's `dex_refs_find_full` case now passes at 3.6 ms / 1,736 KB.

### 7.3 ASan / UBSan recipes

```bash
CC='cc -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer' \
ASAN_OPTIONS='detect_leaks=1:abort_on_error=1' \
UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1' \
  ./tests/run_all.sh --filter 'test_(elf|zip_tools|apk_verify)' --no-metrics
```

The harness forwards `CC` with flags word-split to standalone C tests. Some
wrappers (`arena`, `metrics`, `sysinfo`) quote `$CC` as one executable name and
choose their own sanitizer flags; run those with the default `CC`. Use
`--no-metrics` under ASan because shadow memory inflates RSS.

To rebuild the agent binary with sanitizers, build it yourself (the test
harness never invokes `make`):

```bash
make clean
make CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude -Isrc/android/smali -Isrc/android/arsc -Ivendor/cJSON -Ivendor/linenoise'
```

The fuzz wrappers build their own binaries and do not need `obj/`.

---

## 8. Android integration

### 8.1 `libejcore.so` contents

`android/app/src/main/cpp/CMakeLists.txt` links the non-agentic core:

| Area | Sources |
|---|---|
| ZIP | `src/formats/zip/*.c` |
| TAR / GZIP | `src/formats/archive/*.c` |
| ELF | `src/formats/elf/*.c` |
| Core measurement/mapping | `src/core/{metrics,arena,mmap_file,sysinfo}.c` |
| Core files/processes | `src/core/{fileutil,fileutil_hash,fileutil_rename,fileutil_scan,md5,procman,term}.c` |
| FTP | `src/net/ftp_server*.c`, `src/net/ftp_client*.c` |
| Android formats | `src/android/{axml,arsc,dex,smali,apk,sigkill}/*.c` |
| Crypto | `src/crypto/*.c` |
| JNI | every `app/src/main/cpp/*.c` |

The agent layer (`src/tools`, `src/core/{main,agent,logger}.c`,
`src/net/{http,telegram}.c`) and `src/android/adb` are not linked into the app.
The FTP server/client, file utilities, process manager and PTY engine are
linked because their JNI wrappers call them directly. The shared object is
built with 16 KiB max page size (`-Wl,-z,max-page-size=16384`) and
`ANDROID_STL=none`.

New JNI units:

| File | Functions |
|---|---|
| `ej_jni_elf.c` | `elfReport`, `elfSections`, `elfSymbols`, `elfNeeded` |
| `ej_jni_verify.c` | `verifyApk` |
| `ej_jni_dexan.c` | `dexStats`, `dexRefs`, `dexDiff` |
| `ej_jni_metrics.c` | `metricsRead` |
| `ej_jni_sysinfo.c` | `sysinfoRead` |
| `ej_jni_proc.c` | `procList`, `procInfo`, `procKill` |
| `ej_jni_term.c` | `termOpen`, `termRead`, `termWrite`, `termResize`, `termClose`, `termExec` |
| `ej_jni_archive.c` | `archiveKind`, `archiveList`, `archiveExtract`, `archiveCreate`, `gzipCompress`, `gzipDecompress` |
| `ej_jni_fileutil.c` | `hashFile`, `batchRename`, `chmodPath`, `chownPath`, `findDuplicates`, `diskUsage`, `splitFile`, `joinFile` |
| `ej_jni_ftp.c` | `ftpStart`, `ftpStop`, `ftpStatus` |
| `ej_jni_ftpclient.c` | `ftpConnect`, `ftpClose`, `ftpPwd`, `ftpCwd`, `ftpList`, `ftpDownload`, `ftpUpload`, `ftpDelete`, `ftpRename`, `ftpMkdir` |
| `ej_jni_apkicon.c` | `apkIconList`, `apkIconReplace` |

JNI names follow `Java_org_agentej_android_Native_<method>`. The Kotlin
declarations live in `Native.kt`; no additional registration table is needed.

### 8.2 Return conventions

| JNI method | Success | Fatal failure |
|---|---|---|
| `elfReport` | multi-line report string | `""` |
| `elfSections` / `elfSymbols` / `elfNeeded` | `Array<String>` rows | `null` |
| `verifyApk` | JSON with `"rc":0` | `-1<TAB>detail` |
| `dexStats` / `dexDiff` | JSON object | `-1<TAB>detail` |
| `dexRefs` | JSON array (mode-dependent) | `-1<TAB>detail` |
| `metricsRead` / `sysinfoRead` | JSON object | `-1<TAB>detail` |
| `procList` / `procInfo` / `procKill` | JSON object | `-1<TAB>detail` or JSON with `"status":1` |
| `termExec` | JSON `{status,exit_code,output}` | JSON with `"status":1`; `124` on timeout |
| `archiveKind` / `archiveList` | kind string / `Array<String>` rows | `"unknown"` / `null` |
| `archiveExtract` / `archiveCreate` / `gzip*` | `0<TAB>detail` | `-1<TAB>detail` |
| `hashFile` | `md5=… sha1=… sha256=… crc32=…` text | `-1<TAB>detail` |
| `batchRename` / `chmodPath` / `chownPath` / `findDuplicates` / `diskUsage` / `splitFile` / `joinFile` | JSON object | JSON with an error field |
| `ftpStart` / `ftpStatus` | JSON object | JSON with `"status":-1` and `error` |
| `ftpStop` | `0<TAB>stopped`, `0<TAB>stopping` or `0<TAB>not running` | `-1<TAB>detail` |
| `ftpConnect` | non-zero session handle | `0` |
| `ftpPwd` | path string | `-1<TAB>detail` |
| `ftpList` | `Array<String>` `name<TAB>size<TAB>kind` rows | `null` |
| `ftpCwd` / `ftpDownload` / `ftpUpload` / `ftpDelete` / `ftpRename` / `ftpMkdir` | `0<TAB>detail` | `-1<TAB>detail` |
| `apkIconList` | `Array<String>` rows | `null` |
| `apkIconReplace` | `0<TAB>replaced=N` | `-1<TAB>detail` |

ELF rows are tab-separated:

- Sections: `idx<TAB>name<TAB>type<TAB>addr<TAB>offset<TAB>size<TAB>flags`
  (hex for the last four).
- Symbols: `bind<TAB>type<TAB>value<TAB>size<TAB>name`.
- Needed: library name only.

### 8.3 Screens and routes

| Screen | Route | Entry point |
|---|---|---|
| `ElfScreen` | `Route.Elf(Target)` | FileKind `ELF` (`.so`, `.elf`, `.o`), tap or "Open with"; archive entries too |
| `VerifyScreen` | `Route.Verify(path)` | APK action **Verify signature** (`Act.VERIFY_APK`) |
| `DiagnosticsScreen` | `Route.Diagnostics` | Drawer → Diagnostics |
| `AppManagerScreen` | `Route.AppManager` | Drawer → App manager |
| `ProcessScreen` | `Route.Processes` | Drawer → Processes |
| `TerminalScreen` | `Route.Terminal` | Drawer → Terminal |
| `LogcatScreen` | `Route.Logcat` | Drawer → Logcat |
| `FileToolsScreen` | `Route.FileTools` | Drawer → File tools |
| `ArchiveScreen` | `Route.Archive` | Drawer → Archive |
| `FtpScreen` | `Route.Ftp` | Drawer → FTP server |
| `FtpClientScreen` | `Route.FtpClient` | Drawer → FTP client |
| `MediaScreen` | `Route.Media(Target)` | Audio/video file action or "Open with" |
| `PdfScreen` | `Route.Pdf(Target)` | PDF file action or "Open with" |
| `ApkIconScreen` | `Route.ApkIcon` | Drawer → APK icon |
| `SplitInstallScreen` | `Route.SplitInstall` | Drawer → Split install |

The browser has no route: `Commander` owns two `Pane` instances and
`PaneTabs` (`BrowserTabs.kt`) renders a tab strip per pane.

`Native.dexStats`, `Native.dexRefs` and `Native.dexDiff` exist but are not yet
called by a Compose screen in this checkout. Do not document them as UI
features. `Native.metricsRead` and `Native.sysinfoRead` are used by
`DiagnosticsScreen`; `Native.verifyApk` is used by `VerifyScreen`.

### 8.4 Build and install

Prerequisites from `android/app/build.gradle.kts`: **NDK 27.2.12479018**,
**CMake 3.22.1**, **compileSdk/targetSdk 35** (`platforms;android-35`),
minSdk 26, JDK 17. The Gradle wrapper is present (`android/gradlew`, Gradle
8.9); earlier revisions had no wrapper. The SDK location comes from
`android/local.properties` (`sdk.dir=/path/to/Android/Sdk`) or `ANDROID_HOME`;
`local.properties` is machine-local and ignored by git.

```bash
sdkmanager "platforms;android-35" "ndk;27.2.12479018" "cmake;3.22.1"
cd android
./gradlew :app:assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb shell appops set org.agentej.android MANAGE_EXTERNAL_STORAGE allow
```

Verified on 2026-11-29: `./gradlew :app:assembleDebug` produced
`android/app/build/outputs/apk/debug/app-debug.apk` (**14,600,601 bytes**).
`apksigner verify --print-certs` reports v2 `true` (v1/v3/v3.1/v4 false) with
debug certificate SHA-256
`4b4dfb3686ee4787494833ebf23041d4d742d162380be84f5d712587cfaa93b2`.
`nm -D` on the packaged arm64-v8a `libejcore.so` shows the earlier seven
exports (`metricsRead`, `sysinfoRead`, `elfReport`, `verifyApk`, `dexStats`,
`dexRefs`, `dexDiff`) plus the new `proc*`, `term*`, `archive*`/`gzip*`,
file-utility, `ftp*` (server and client), and `apkIcon*` symbols. The current
APK was installed and `MainActivity` launched (`Status: ok`); `libejcore.so`
loaded. Screenshots were captured for App manager, Processes, Terminal,
File tools, Archive, FTP server, Media (WAV), PDF (one page), Diagnostics and
drawer/tabs. FTP client, APK icon, Split install and Logcat were not
individually screenshot-verified.

### 8.5 Android limitations

- The debug APK builds, installs and launches with `libejcore.so` loaded on an
  emulator (2026-11-29). Screenshots were captured for App manager, Processes,
  Terminal, File tools, Archive, FTP server, Media, PDF, Diagnostics and
  drawer/tabs; FTP client, APK icon, Split install and Logcat layouts were not
  individually screenshot-verified. The older device table in
  `android/README.md` covers the pre-existing screens.
- `FileKinds` decides "ELF" from the file extension (`.so`, `.elf`, `.o`), not
  from the ELF magic. A misnamed file gets the wrong default action; the
  parser itself still validates the magic.
- DEX analysis (`dexStats`, `dexRefs`, `dexDiff`) is still JNI-only, with no UI
  consumer. Device `sysinfo` is now shown by `DiagnosticsScreen`.
- The app links a subset of the core; `src/tools` behavior described in this
  document is not available inside `libejcore.so` unless a JNI wrapper calls
  the corresponding core API. The FTP server/client, process/terminal, archive,
  file-utility and icon modules have JNI wrappers and are linked.

---

## 9. Test suite

`tests/run_all.sh` is the single native test entry point. It never builds
`agent-ej` or writes `obj/`; build first.

```bash
make -j                 # or: make release
make test               # ./tests/run_all.sh
make test FAST=1        # ./tests/run_all.sh --fast
make test FILTER=elf    # ./tests/run_all.sh --filter 'elf'
```

| Option | Meaning |
|---|---|
| `--list` | Discover tests (heavy tests get ` (heavy)`), then exit |
| `--filter REGEX` | POSIX ERE over the full test name (`tests/...`) |
| `--fast` | Skip tests tagged heavy in their first 40 lines |
| `--timeout SEC` | Per-test timeout, default 600; applies to C compile and run separately |
| `--fail-fast` | Stop after the first failure |
| `--verbose`, `-v` | Print captured output for passing/skipped tests too |
| `--json PATH` | Write the machine-readable summary; relative paths resolve from the invocation directory |
| `--no-metrics` | Do not wrap commands with `time(1)`; wall time is still measured |

### 9.1 Pass, fail and skip

- Exit `0`: pass.
- Exit `77`: skip.
- Exit `0` with the first non-empty output line starting `skip:` or `SKIP:`
  (case-insensitive): skip.
- Any other exit status: fail. A `timeout(1)` expiry (typically `124`) is a
  failure with `timeout after Ns` in the detail.

Tests are discovered as `tests/test_*.sh` (run with `bash`) and
`tests/test_*.c` **without** a matching `.sh` (compiled directly). A `.c` with
a matching `.sh` is left to that script. `tests/lib.sh` is a helper, not a
test. See `tests/README.md` for the full contract and discovery rules.

### 9.2 Adding a C test

A self-contained C test needs no build step; the harness compiles it with
`${CC:-cc} -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude ...`. If it needs
project sources, add a wrapper:

```bash
#!/usr/bin/env bash
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
"${CC:-cc}" -std=c11 -D_POSIX_C_SOURCE=200809L -I"$ROOT/include" \
    -o "$OUT/t" "$ROOT/tests/test_foo.c" "$ROOT/src/where/foo.c"
"$OUT/t"
```

Mark a heavy test with `# HEAVY:` or `// HEAVY:` in the first 40 lines.

### 9.3 250-LOC rule

`AGENTS.md` §2 limits source files to 250 lines. The harness does not enforce
this globally. `tests/test_elf.sh` and `tests/test_elf_tools.sh` check the ELF
parser/tool files and `test_elf_tools.c`; other subsystems rely on review.

Counting non-blank, non-comment-only lines (2026-11-29 audit), **all 38 new
production `.c` files are within 250 lines**; there are zero violations. The
previous single over-limit file, `tool_zip_util.c`, was split into
`tool_zip_util.c` (204) and `tool_zip_walk.c` (54), both under the limit. That
is the original 37-file audit set plus the new walker. In particular,
`format_dex_stats.c` (248) and `format_dex_diff.c` (244) remain inside the
effective-line limit.

Pre-existing files over the limit (not introduced by this batch):

| Effective lines | File |
|---:|---|
| 707 | `src/android/smali/smali_pool.c` |
| 606 | `src/android/dex/format_dex_smali_method.c` |
| 518 | `src/android/axml/format_axml_encode.c` |
| 512 | `src/android/smali/smali_insn_parser.c` |
| 499 | `src/android/smali/smali_parser.c` |
| 417 | `src/tools/tool_apk.c` |
| 404 | `src/android/dex/format_dex_disasm.c` |
| 332 | `src/core/agent.c` |
| 302 | `src/android/arsc/format_arsc_toml.c` |
| 287 | `src/tools/tool_dex.c` |
| 279 | `src/android/apk/format_apk_decode_arsc.c` |
| 270 | `src/android/smali/smali_encoder.c` |

`smali_writer.c` is under the limit by this count (it was listed as an
example in earlier drafts).

### 9.4 Current status

Measured on 2026-11-29 with the release build (615,752 bytes, statically
linked and stripped):

```text
./tests/run_all.sh
  total 39  pass 38  fail 0  skip 1  wall 84.820s  peak_rss 420840 KB
```

The single skip is the opt-in `test_debug_inflate.sh` tracer
(`EJ_DEBUG_INFLATE=1` enables it). The suite is green. Directly measured
sub-suites:

| Check | Result |
|---|---|
| `test_axml_arsc_fuzz.sh` | 18/18 checks, 0 failed; 500 AXML + 500 ARSC mutations per campaign, truncation sweep, 6/6 regression repros clean |
| `test_dex_fuzz.sh` | 500 + 500 iterations, 0 crashes, 0 hangs; 7/7 regression repros clean; corpus clean |
| `test_smali_stress.sh` | 26/26 checks, 300 classes / 6,000 methods, DEX 456,844 bytes, wall 0.10 s, peak 30,720 KiB |
| `test_elf.sh`, `test_elf_tools.sh` | pass (plain + ASan/UBSan) |
| `test_apk_verify.sh` | pass (15 checks) |
| `test_zip_tools.sh` | pass |
| `test_archive.sh`, `test_fileutil.sh`, `test_procman.sh`, `test_term.sh`, `test_ftp.sh`, `test_ftp_client.sh`, `test_apk_icon.sh` | pass; the new MT-parity groups (plain + ASan/UBSan where applicable) |

The 23-case native benchmark guardrail (`benchmark/metrics_native.py --suite
all --repeat 3`) measures **23/23 pass**: 918.1 ms summed wall, 898.5 ms CPU
and 44,532 KB peak RSS. Current points: `verify_apk` 482.5 ms / 25,592 KB,
`analyze_apk` 322.6 ms / 44,532 KB, `arsc_info` 9.2 ms / 12,872 KB and
`dex_refs_find_full` 3.6 ms / 1,736 KB. This supersedes the earlier
baseline and includes the `dex_refs` lifetime fix.

---

## 10. What is still not perfect

- **ELF is read-only.** No writes, no disassembly, no ARM/Thumb/AArch64
  decoding, no relocation/PLT analysis. The parser reports metadata; it is not
  a code analyzer.
- **ELF caps are silent.** `elf_info.section_list` stops at 512 sections and
  `needed` at 4096 without a per-tool truncated flag. `elf_strings` is a raw
  printable scan and can be pointed at non-ELF data.
- **v1 CMS is not verified.** `v1: 1` means digest-consistent, not
  cryptographically signed. RSA-PSS, ECDSA, DSA and verity schemes are
  unsupported and produce `0`; no certificate chain, trust, validity or
  revocation checks are performed.
- **APK verifier limits.** RSA only up to 2048 bits, PKCS#1 v1.5 only; ZIP64
  APKs and CD/EOCD gaps are rejected. `verify_apk` exits 0 for a readable APK
  even when its signature verdicts are 0; scripts must parse the JSON.
- **ZIP64 is unsupported.** `zip_info` can report the sentinel, but
  `zip_list`/`zip_test`/`zip_extract` reject it and `zip_create` cannot emit
  it. ZIP creation does not preserve timestamps, permissions, ownership or
  explicit directory entries, and `align` affects stored entries only.
- **Inflate caps and trailing bytes.** The default `zip_inflate()` ceiling is
  256 MiB; entries declaring up to 1 GiB can still fail if the stream expands
  past the lower ceiling. Trailing compressed bytes after the final block are
  not rejected. APK verification inherits the 256 MiB inflate ceiling.
- **DEX xrefs are O(n) per query.** There is no persistent index; each
  `dex_refs` query rescans the instruction stream. `dex_diff` ignores debug
  info and normalizes reference operands, so it is semantic rather than a
  textual smali diff; examples are capped at 50.
- **`dex_refs` lifetime is now covered by a regression test.** The CLI
  wrapper keeps the DEX image alive until `dex_refs_close()`; the 12-class
  ASan/UBSan case in `test_dex_analysis.sh` exercises callers/find/callees
  and the full benchmark case passes. Keep that test in the loop when
  changing the wrapper.
- **`dex_parse()` relies on a separate validation pass.** The analysis entry
  points call `dexan_validate()` before `dex_parse()`, and the fuzz regressions
  are now clean, but the legacy parser still trusts its input if called
  directly without that guard.
- **Process vs device metrics are separate.** `metrics` is this process only
  and `ru_maxrss` excludes children; `sysinfo` is the host/device `/proc` view.
  Android's Diagnostics screen shows both process and device metrics; the two
  are sampled independently.
- **`EJ_METRICS` is a log, not a JSON API.** The per-tool fields are inside an
  escaped `details` string in `agent-ej.log`; the log path is relative to the
  current directory, and only `tools_execute()` calls are measured.
- **Arena adoption is partial.** The arena exists and is tested, but the
  production parsers do not use it yet. mmap adoption covers ELF/JNI analysis,
  not all legacy ZIP/DEX paths.
- **Android screen verification is incomplete.** The debug APK installs and
  launches with `libejcore.so` on an emulator; screenshots cover App manager,
  Processes, Terminal, File tools, Archive, FTP server, Media, PDF, Diagnostics
  and drawer/tabs. FTP client, APK icon, Split install and Logcat were not
  individually screenshot-verified. DEX analysis is still JNI-only. The
  NDK, CMake and platform versions are pinned as listed above.
- **The 250-LOC rule is not globally enforced.** All new production files
  now comply, but twelve pre-existing files still exceed 250 effective lines;
  only the ELF tests check line counts. The `tool_zip_util.c` split into
  `tool_zip_util.c` (204) and `tool_zip_walk.c` (54) closed the last new
  violation.
