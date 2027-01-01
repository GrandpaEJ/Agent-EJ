# Native tools roadmap — jadx / dex2jar parity in C

Goal: every tool MT Manager / NP Manager offers (and the classic JVM tools they
wrap) runs **natively in C** inside `libejcore`, usable from both the
`agent-ej` CLI and the EJ Manager Android app.

It cannot be done in one sitting, so this file pins the structure, order and
acceptance tests. Each phase becomes its own small `src/<area>/` module with
the usual rules (C11, ≤250 LOC/file, no globals, no external deps, core files
listed in `lib/core_sources.txt`).

## Current state (verified 2027-01-01)

| Area | Native C status |
|---|---|
| ZIP / TAR / GZIP read+write | done (`src/formats/`) |
| APK decode / build / merge / sign v1+v2+v3 / verify / zipalign | done (`src/android/apk/`) |
| AXML decode + encode + repair | done (`src/android/axml/`) |
| ARSC parse + strings + compile XML→ARSC | done (`src/android/arsc/`) |
| DEX → Smali (113/113 byte-identical baksmali) | done (`src/android/dex/`) |
| Smali → DEX | done (`src/android/smali/`) |
| ELF read-only parser / hardening report | done (`src/formats/elf/`) |
| Signature-check killer, deobfuscation (R8 map + heuristics) | done (`src/android/sigkill/`, `src/android/smali/`) |
| **Java source decompiler (jadx)** | **partial — first pass** (`src/decompile/`, `decompile_java` CLI tool for `.dex` and multi-dex `.apk`/`.zip`; typed registers, CFG state-machine structuring, if/loops/switch/try-catch, `StringBuilder` chains, arrays, inner classes, lambda synthetic classes, Java enums) |
| **DEX → JAR (classfile writer)** | done (`src/classfile/`, `dex_to_jar` CLI tool + Android **Dex → JAR** file action; Java 5 class files, no StackMapTable) |
| **JAR → DEX (classfile reader)** | done (`src/classfile/`, `jar_to_dex` CLI tool + Android **JAR → DEX** file action; `StringConcatFactory` indy rewritten to `StringBuilder`, `multianewarray` via `Array.newInstance`; lambdas/other indy skipped) |
| **Class-file bytecode translation limits** | DEX→JVM is a register-to-locals linear translation; `fill-array-data` for arrays not created by `new-array`/`filled-new-array` in the same register, `invoke-polymorphic`/`invoke-custom` and method-handle constants are skipped |
| **JAR / AAR archive aware tools** | partial (plain zip only) |
| 9-patch decode/encode, adaptive icon rewrite | missing |
| Root file manager / mount R/W | not native (platform restriction) |

## Shared-library contract

```
lib/core_sources.txt  ──▶  Makefile `make lib`  ──▶  libejcore.a (host, CLI side)
                      └──▶  android/.../CMakeLists.txt ──▶ libejcore.so (JNI)
```

- A new tool = core `src/.../*.c` + public header in `include/` + entry in
  `lib/core_sources.txt`.
- CLI exposure: schema in `src/tools/tool_schema_*.c`, dispatch in
  `src/tools/tool_exec_ext.c`.
- Android exposure: `external fun` in `Native.kt` → `ej_jni_*.c` → Compose
  screen or action on the file row.
- Same core function called by both; never shell out, never fork a JVM.

## Phase 1 — JAR/classfile bridge (`src/classfile/`)

The smallest missing payload (NP Manager's "dex→jar" / "jar→dex").

1. `classfile_write.c` — emit a Java `.class` file from a parsed DEX class:
   constant pool (UTF8, Class, NameAndType, Fieldref, Methodref, InterfaceMethodref),
   access flags, fields, methods, `Code` attribute with `BranchTarget` fixups,
   `Exceptions`, `LineNumberTable`, `SourceFile`, annotations.
2. `dex_to_jar.c` + tool `dex_to_jar` — one or every `classesN.dex` → `.jar`
   (ZIP store/deflate, deterministic timestamps like `zip_create`).
3. `classfile_read.c` + `jar_to_dex.c` + tool `jar_to_dex` — parse `.class`,
   map bytecode back to DEX through the existing smali/DEX writer. Done in
   `jcf_*.c` (classfile reader), `jvm_*.c` (bytecode decoder + smali emitter)
   and `jar_to_dex.c`; needs `jar_to_dex` in the CLI and the app.
4. Android: file action **Dex → JAR** and **JAR → DEX** on `.dex`/`.apk`/`.jar`. Done.

Acceptance: a round-trip `dex → jar → dex` produces a loading DEX (run
`dexdump -d` / `dalvikvm -c`), and `javap -p -c` can read the written class
files.

## Phase 2 — Java decompiler (`src/decompile/`)

jadx-class output, layered so each piece is testable on its own:

| Step | Module | What it does |
|---|---|---|
| IR | `decompile/ir.c` | lift DEX/smali instructions into a typed expression/statement IR |
| CFG | `decompile/cfg.c` | basic blocks, edges, dominators, try/catch ranges |
| Structuring | `decompile/struct.c` | loops, if/else, switch, break/continue, goto cleanup |
| Expressions | `decompile/expr.c` | register→variable folding, `if`-conversion, short-circuit `&&`/`||`, casts |
| Types | `decompile/types.c` | primitive/array/object inference, generics from signatures, lambda/enum hints |
| Emit | `decompile/java_emit.c` | Java source with annotations, fields, methods, inner classes |
| Driver | `decompile/*.c` + tool `decompile_java` | `.dex`/`.apk` → `.java` tree; optional single class |

**First pass implemented** (`src/decompile/`, 2027-01-01): `dc_analyze.c`
(register kinds via the classfile dataflow + array-descriptor dataflow),
`dc_insn*.c` (move/const/field/array/arith/invoke lifting), `dc_method.c` +
`dc_flow.c` (typed register variables, basic blocks, state-machine
structuring, packed/sparse switch, try/catch with `instanceof` dispatch and a
generic sneaky-throw helper), `dc_class.c` (top-level class per DEX class,
fields, constructors, static initializer helper), `dc_dex.c` driver and tool
`decompile_java`. Verified: decompiled `T`/`T2`-style fixtures compile with
`javac` and run with the same output as the original classes. Enums are emitted as `enum` types with constants in declaration order
(recovered from `<clinit>`) and compiler-generated members skipped. Branched constructors decompile when the `super()`/`this()` call is the first
instruction. Remaining: loop/if pretty-printing instead of the state machine,
annotations, enum constructor arguments and constant bodies, constructors whose
`this(...)` argument is computed before the call.

Order inside the phase: IR + CFG → emit straight-line methods → branches →
loops/switch → try/catch → type recovery.

Acceptance: decompile the test corpus APK; output compiles with `javac`
(best-effort, no syntax errors) and method counts match `dex_stats`.

## Phase 3 — MT/NP parity leftovers

- 9-patch (`npTc`) decode to `.9.png` and encode back.
- Adaptive-icon + `roundIcon` rewrite in `apk_icon_replace`.
- Manifest **form editor** model (typed fields, not raw XML only).
- Smali editor undo/redo history and per-project backup/restore.
- RAR / 7Z / XZ / BZIP2 — only if zero-dep decoders stay small; otherwise
  leave documented as absent (no shell-out rule).
- Root file manager / mount R/W — needs a privileged helper; excluded by
  design.

## Ground rules for every phase

1. Core only: `lib/core_sources.txt` updated once; both builds must compile.
2. Tests in `tests/` with a real fixture, added to `tests/run_all.sh`.
3. No new third-party runtime; pure C11 + POSIX/bionic.
4. Android screen only after the C tool works from the CLI (`./agent-ej tool ...`).
5. Benchmark: every new tool must stay under the `benchmark/thresholds.json`
   RSS budgets.
