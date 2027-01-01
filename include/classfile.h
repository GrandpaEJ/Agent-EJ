#ifndef CLASSFILE_H
#define CLASSFILE_H

#include <stddef.h>
#include <stdint.h>

/*
 * Native DEX -> JAR bridge (docs/NATIVE_TOOLS_ROADMAP.md Phase 1).
 *
 * Every class of a .dex image is rendered with the native smali disassembler,
 * parsed back with the smali parser and emitted as a JVM .class file (major
 * version 49, no StackMapTable) inside a ZIP archive.
 *
 * dex_to_jar          - read a .dex file, write out_jar
 * dex_to_jar_mem      - same for an in-memory DEX image
 * dex_to_jar_add_zip  - add the classes of one DEX image to an open zip_writer
 * cf_last_error       - last failure reason ("" when none)
 */
int dex_to_jar(const char *dex_path, const char *out_jar);
int dex_to_jar_mem(const uint8_t *dex, size_t size, const char *out_jar);
int dex_to_jar_add_zip(void *zip_writer, const uint8_t *dex, size_t size,
                       int *classes_out, int *skipped_out);

/* JAR/.class -> DEX (Phase 1b): parse every .class entry, emit smali through
 * the JVM bytecode translator and assemble with the native smali assembler.
 * `report` (optional) receives "N classes, M skipped, K dex". Returns 0/-1. */
int jar_to_dex(const char *in_jar, const char *out_dex, char *report, size_t cap);
const char *cf_last_error(void);

#endif
