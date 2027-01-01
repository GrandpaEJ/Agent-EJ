#ifndef DECOMPILE_H
#define DECOMPILE_H

#include <stddef.h>

/*
 * Native DEX -> Java source decompiler (docs/NATIVE_TOOLS_ROADMAP.md Phase 2).
 *
 * Every class of a .dex image is disassembled with the native smali writer,
 * lifted to Java statements through a typed register model and a state-machine
 * structurer, and written under out_dir as <package path>/<Class>.java.
 *
 * decompile_dex        - decompile a .dex file into a Java source tree
 * dc_last_error        - last failure reason ("" when none)
 */
int decompile_dex(const char *dex_path, const char *out_dir, char *report, size_t cap);
const char *dc_last_error(void);

#endif
