# Agent EJ test harness

`tests/run_all.sh` is the single entry point for the native test suite. It is
resource-aware: every test is timed, and max RSS/CPU are recorded when a
GNU-compatible `time(1)` is available. The harness itself has no build step
and no Java dependency.

> **No-build rule:** the runner never invokes `make` and never writes `agent-ej`
> or `obj/`. Build the binary/objects you need beforehand. Tests that require a
> missing artifact skip or fail on their own; the harness reports the result.

## Quick start

```sh
make -j                            # build agent-ej yourself
./tests/run_all.sh --fast          # skip tests tagged heavy
./tests/run_all.sh                 # full suite
./tests/run_all.sh --list          # discover only
./tests/run_all.sh --filter smali  # ERE on the full test name
```

All tests run from the repository root with `EJ_TEST=1`,
`AGENT_EJ="$ROOT/agent-ej"`, and the caller's `CC`, `ANDROID_HOME`, etc.
inherited. Output is captured; a failure prints the last 40 lines with the test
name. Exit status is `0` when every test passed or skipped, `1` when any test
or the JSON write failed.

## Options

| Option | Meaning |
|---|---|
| `--list` | List discovered tests (heavy ones get a ` (heavy)` suffix), then exit. |
| `--filter REGEX` | Run only tests whose full name or basename matches the POSIX ERE (names include the `tests/` prefix). |
| `--fast` | Skip tests tagged heavy (`# HEAVY:` / `// HEAVY:`, or `EJ_HEAVY=1`). |
| `--timeout SEC` | Per-test timeout, default `600`. Applies to C compilation and execution separately. |
| `--fail-fast` | Stop after the first failure. The summary counts only tests actually run. |
| `--verbose`, `-v` | Also print captured output for passing/skipped tests. |
| `--json PATH` | Write the machine-readable summary. Relative paths are from the invocation directory. |
| `--no-metrics` | Do not wrap commands with `time(1)`; wall time is still measured. |
| `-h`, `--help` | Usage. |

Environment knobs:

| Variable | Meaning |
|---|---|
| `CC` | Compiler for C-only tests; may contain flags, e.g. `CC='cc -fsanitize=address'`. |
| `EJ_TIME` | GNU-compatible time command. Default: `/usr/bin/time`, then `busybox time`. |
| `EJ_HEAVY=1` | Treat every test as heavy. Mainly useful for exercising `--fast`. |
| `EJ_TESTS_DIR` | Internal discovery override used by `test_harness_self.sh`; relative paths resolve from the invocation cwd. |
| `ANDROID_HOME`, `ANDROID_SDK_ROOT` | Android SDK roots. When both are unset, tests fall back to `sdk.dir` in `android/local.properties`, then `$HOME/Android/Sdk`. |
| `APKSIGNER`, `JARSIGNER`, `BAKSMALI`, `SMALI` | Optional oracle/tool overrides. The runner prepends `tests/bin` to `PATH`, where a `baksmali` shim uses the smali jars already bundled with the Android SDK or Android Studio. |

## Discovery rules

- Every `tests/test_*.sh` is run with `bash` (execute bits are not required).
- Every `tests/test_*.c` **without** a matching `tests/test_*.sh` is a
  standalone C test and is compiled directly:

  ```sh
  ${CC:-cc} -std=c11 -D_POSIX_C_SOURCE=200809L \
      -Iinclude -Isrc/android/smali -Isrc/android/arsc \
      -Ivendor/cJSON -Ivendor/linenoise test.c -o /tmp/test.bin
  ```

  The binary runs from the repository root with the same environment and
  timeout.
- A `.c` **with** a matching `.sh` is left to that script. This is how tests
  that need extra project sources, sanitizer flags, or fixtures avoid a
  duplicate (and normally failing) single-TU build.
- `tests/lib.sh` is a helper, not a test; `run_all.sh` does not match the
  pattern. `test_harness_self.sh` is itself discovered and runs the harness
  against a throwaway suite.

C-only tests must be self-contained. If a test needs project source files, add
a wrapper instead of relying on the direct compile:

```sh
#!/usr/bin/env bash
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
"${CC:-cc}" -std=c11 -D_POSIX_C_SOURCE=200809L -I"$ROOT/include" \
    -o "$OUT/t" "$ROOT/tests/test_foo.c" "$ROOT/src/where/foo.c"
"$OUT/t"
```

## Test contract

- Exit `0`: pass.
- Exit `77`: skip (Automake convention).
- Exit `0` with the first non-empty output line starting `skip:` or `SKIP:`
  (case-insensitive): skip. This accommodates tests that print
  `skip: aapt2 not found`.
- Any other exit status: fail. `timeout(1)` expiry (status 124) is a failure
  with `timeout after Ns` in the detail.
- If `timeout(1)` is missing, the harness prints a warning and runs without a
  timeout (the tests still run; nothing is silently dropped).
- The harness kills the whole test process tree on `INT`/`TERM`/`HUP`,
  removes its temp directory, and exits `130` for an interrupt.

## Metrics and JSON

Wall time is always recorded with `date +%s%N` (falling back to bash
`SECONDS`). Max RSS and user/system CPU are collected by wrapping the command:

```sh
time -o metrics -f '%M %U %S' timeout 600 bash tests/test_foo.sh
```

`/usr/bin/time` is preferred; `busybox time` is used when GNU time is absent;
`EJ_TIME` overrides both. If neither exists, `--no-metrics` behaviour is used
automatically and the summary prints `peak_rss n/a`.

The summary also prints wall time and the peak RSS across all tests. A typical
line is:

```text
ok 12 - tests/test_smali_diagnostics.sh (81ms, rss 2924KB, cpu 0.08+0.01s)
```

`--json PATH` writes exactly this shape (numbers unquoted):

```json
{"total":2,"pass":1,"fail":1,"skip":0,"wall_s":1.234,"peak_rss_kb":2924,"tests":[{"name":"tests/test_a.sh","status":"pass","wall_ms":120,"rss_kb":2924,"detail":""},{"name":"tests/test_b.sh","status":"fail","wall_ms":1114,"rss_kb":0,"detail":"exit 1"}]}
```

`status` is `pass`, `fail`, or `skip`. `rss_kb` is `0` for skips and for
unmeasured tests. `detail` is a short reason (`exit 3`, `timeout after 600s`,
`heavy (--fast)`, a `skip:` line). The JSON is written through a temp file and
renamed, so an interrupted/failed write does not leave a partial report.

## Tagging heavy tests

Put a marker in the first 40 lines of the `.sh` or `.c`:

```sh
# HEAVY: needs a full baksmali round trip
```

```c
// HEAVY: builds a large fixture
```

`--fast` skips the whole file (the marker is file-level, not per subtest).
The current suite has no effective heavy markers, so `--fast` and the full run
select the same files until one is added. `EJ_HEAVY=1 ./tests/run_all.sh --fast`
treats every file as heavy, which is useful when checking the skip path.

## Memory testing

Use sanitizers for correctness and the harness metrics for footprint. The
runner cannot rebuild `agent-ej`; sanitizer flags reach standalone C tests and
any shell test that honours `CC`.

```sh
CC='cc -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer' \
ASAN_OPTIONS='detect_leaks=1:abort_on_error=1' \
UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1' \
  ./tests/run_all.sh --filter 'test_elf|test_mmap_file' --no-metrics
```

Some wrappers run their own sanitizer builds and quote `$CC` as a single
executable name (`arena`, `metrics`, `sysinfo`); run those with the default
`CC` and let the wrapper choose its flags. The harness itself forwards
`CC` with flags word-split to standalone C tests.

`--no-metrics` is intentional here: ASan's shadow memory inflates RSS, so the
number is not comparable to a normal build. Wall time remains useful.

For leak checks on the actual agent binary, run it under Valgrind directly:

```sh
valgrind --leak-check=full --show-leak-kinds=all --error-exitcode=99 \
  ./agent-ej tool smali_assemble src_dir=/tmp/smali out_dex=/tmp/out.dex
```

For a hard memory ceiling, wrap the test yourself with `ulimit -v` (Linux) or
`ulimit -m` where supported; the harness does not impose an RSS limit because
the value is platform-dependent.

## Current test inventory

The list is grouped by subsystem. `./tests/run_all.sh --list` is authoritative
if files change. As measured on 2026-11-29, discovery finds **39 tests**: 38
pass, 0 fail, 1 skip (`test_debug_inflate.sh`, opt-in tracer), wall 84.8 s with
metrics and peak RSS 420,840 KB. The 23-case native benchmark guardrail
(`benchmark/metrics_native.py --suite all --repeat 3`) is exercised by
`test_rss_budget.sh`, which passed in this run.

| Group | Tests | Notes / prerequisites |
|---|---|---|
| Harness | `test_harness_self.sh` | Self-contained; synthetic pass/fail/skip/heavy/C tests. |
| Core / memory | `test_arena.sh`, `test_metrics.sh`, `test_mmap_file.sh`, `test_sysinfo.sh` (+`.c`), `test_sysinfo_tool.sh`, `test_rss_budget.sh` | `cc`; arena/mmap/sysinfo wrappers also try ASan/UBSan; the tool test compiles `src/core/sysinfo.c` + vendored cJSON without `obj/`. `test_rss_budget.sh` runs the quick `benchmark/metrics_native.py` suite under its budgets and checks that a failing threshold is detected. |
| ZIP / deflate | `test_deflate_roundtrip.sh` (+`.c`), `test_inflate_fuzz.sh`, `test_inflate_limits.sh`, `test_zip_tools.sh`, `test_zip.sh` (+`.c`), `test_zip_deflate.sh` (+`.c`), `test_debug_inflate.sh` (+`.c`) | Deflate round trip needs `cc` + `python3` (zlib oracle). Fuzz/limits and `test_zip_tools.sh` build their sources with ASan/UBSan; `test_zip_tools.sh` also exercises large archives. `test_zip.sh` and `test_zip_deflate.sh` link `src/formats/zip/*.c` directly; `test_debug_inflate.sh` is an opt-in tracer (`EJ_DEBUG_INFLATE=1`) and skips by default. |
| Archives | `test_archive.sh` | TAR (ustar, PAX, GNU long names, hostile paths) and GZIP (multi-member, header flags, CRC/ISIZE). Scratch ASan/UBSan build; no project Makefile or `agent-ej` rebuild. |
| File utilities | `test_fileutil.sh` | Plain and ASan/UBSan builds. Streaming hashes, batch rename (dry-run and apply), chmod/chown, duplicate finder, disk usage, split/join and error paths. |
| Processes / terminal | `test_procman.sh`, `test_term.sh` | Plain and ASan/UBSan. `/proc` listing/detail/signals and the tool JSON; PTY fork/exec, resize, timeout and `term_exec`. Leak detection is disabled for fork/exec terminal cases (ASan does not follow `exec`). |
| FTP | `test_ftp.sh` | Requires `python3`; starts the native server on `127.0.0.1:0` and uses `ftplib` for listing, RETR/STOR, rename/delete, read-only refusals, traversal and symlink-escape rejection, idle timeout. Plain and ASan/UBSan builds. |
| FTP client | `test_ftp_client.sh` | Builds the C client and native server in `/tmp`; start the server in-process, then exercise connect, list, get, put, rename, delete, mkdir and error paths. Plain and ASan/UBSan builds; the 250-LOC check covers the client sources. |
| APK icon | `test_apk_icon.sh` | Self-contained binary-AXML/ARSC/ZIP fixture; when the Android SDK is present it also builds a real `aapt2` APK with two density PNGs and verifies the replacement bytes. ASan/UBSan. |
| Resource table (ARSC) | `test_arsc_encode.sh`, `test_arsc_compile_xml.sh`, `test_arsc_values.sh` (+`.c`) | `python3`, `cmp`, `unzip`; `test_arsc_values.sh` also needs `aapt2` and `android.jar` from the discovered SDK. It compiles the ARSC sources with `${CC:-cc}`, so no `zig` or `obj/` is required. |
| ELF | `test_elf.sh` (+`.c`), `test_elf_tools.sh` (+`.c`) | `cc`; both run plain and ASan/UBSan builds. `test_elf.sh` covers the parser; `test_elf_tools.sh` covers the CLI wrappers and the 250-LOC check. |
| Native RE integration | `test_re_tools.sh` | Uses `agent-ej`; smoke-tests the ELF, ZIP, `verify_apk`, `dex_stats`/`dex_refs`/`dex_diff` and `sysinfo` tool registrations/output. |
| DEX | `test_dex_analysis.sh` (+`.c`) | Builds the native DEX analysis sources with `cc`; uses `agent-ej` for the fixture when present, otherwise runs the malformed-input cases. Includes a 12-class `dex_refs` callers/find/callees regression through the CLI wrapper under ASan/UBSan (input-lifetime guard). |
| Fuzzing | `test_axml_arsc_fuzz.sh`, `test_dex_fuzz.sh` | ASan/UBSan harnesses. AXML/ARSC: 500 + 500 mutations, truncation sweep, real seeds and 6 known repros (18 checks). DEX: two 500-iteration campaigns, 7 known repros and a corpus run; current result 0 crashes, 0 hangs. |
| Smali / DEX | `test_smali_annotations.sh`, `test_smali_diagnostics.sh`, `test_smali_pool_check.sh` (+`.c`), `test_smali_register_limits.sh`, `test_smali_roundtrip.sh`, `test_smali_stress.sh` | The assembler tests use `agent-ej`; `pool_check` compiles its validator sources with `${CC:-cc}` (no `zig`/`obj/`); `roundtrip` needs `baksmali` on `PATH` (the runner provides `tests/bin/baksmali` when the SDK jars are present) and optionally `smali`. `stress` assembles 300 classes / 6,000 methods and checks round-trip and RSS (26 checks). |
| APK signing | `test_apk_signing.sh`, `test_apk_v1_signing.sh`, `test_apk_verify.sh` (+`.c`) | `agent-ej`; `apksigner`/`jarsigner`/`openssl` are optional oracles. `test_apk_verify.sh` builds its C test with ASan/UBSan and uses the full APK fixture when its tools are present. The signing scripts resolve the SDK from `ANDROID_HOME`, `ANDROID_SDK_ROOT`, `android/local.properties`, or `$HOME/Android/Sdk`; a missing `apksigner` becomes skip lines, not an unbound-variable error. |
| Fixtures / oracles | `arsc_build.py`, `arsc_dump.py`, `arsc_xml_probe.py`, `dex_invariants.py`, `sdk.sh`, `bin/baksmali` | Helpers only; not discovered. `sdk.sh` resolves the Android SDK/tools; `bin/baksmali` runs the smali jars bundled with the SDK or Android Studio. |

### Legacy C-only wrappers

`test_zip.c`, `test_zip_deflate.c`, and `test_debug_inflate.c` predate the
wrapper convention and therefore have matching `.sh` files:

- `test_zip.sh` and `test_zip_deflate.sh` link `src/formats/zip/*.c` and run
  against a private scratch directory. Discovery must not compile their `.c`
  files directly (the harness omits any `.c` with a matching `.sh`).
- `test_debug_inflate.c` is an ad-hoc Huffman tracer, not a regression test.
  `test_debug_inflate.sh` skips by default; set `EJ_DEBUG_INFLATE=1` to build
  and run it against a generated deflate fixture. The tracer's private decoder
  is known-stale (it reports `FAIL at li=` on valid streams), while the product
  path is covered by `test_zip_deflate.sh`.

Environment-dependent tests skip when their tools are absent. No test needs
`zig`, `make`, or `obj/`; tests that need a prebuilt `agent-ej` report when it
is absent. The `environment:` line printed by the runner
summarises `cc`, `java`, `baksmali`, `smali`, `apksigner`, and `time`; the
per-test detail and JSON say why a test was skipped.

## Suggested Makefile integration

Not applied here (the Makefile is intentionally untouched). For a repo-level
target:

```make
.PHONY: test test-all
test:
	./tests/run_all.sh --fast

test-all:
	./tests/run_all.sh
```

For CI with artifacts, add `--json test-results.json` and archive that file.
