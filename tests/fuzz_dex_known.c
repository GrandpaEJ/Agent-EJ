/* Embedded regression reproducers for fuzz_dex.
 *
 * These are the crashes this harness found before a bounds guard was added to
 * the tree.  dex_guard_image() now rejects them; --repro verifies that they
 * stay rejected instead of reproducing the old fault. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fuzz_dex_internal.h"

#include <stdlib.h>
#include <string.h>

/* Regression reproducer for the unvalidated-header bug:
 *   header_size = 0x70, string_ids_size = 1 (at 0x38),
 *   string_ids_off = 0x1000 (at 0x3c), file size = 0x70.
 * Before the guard, dex_parse() skipped the table allocation
 * (0x1000 + 4 > 0x70) but parse_dex_strings() still indexed string_ids[0]
 * (originally format_dex_parse.c:49).  dex_guard_image() now rejects it. */
static const uint8_t KNOWN_REPRO[0x70] = {
    0x64, 0x65, 0x78, 0x0a, 0x30, 0x33, 0x35, 0x00, /* "dex\n035\0" */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x70, 0x00, 0x00, 0x00, /* header_size */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, /* string size/off */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

_Static_assert(sizeof(KNOWN_REPRO) == 0x70, "known reproducer must be 0x70");

/* Regression reproducer for the out-of-memory path: class_defs_size is huge;
 * before the guard, calloc() failed in dex_parse() before ctx->classes was
 * set, then dex_free()'s class loop dereferenced the NULL array (originally
 * format_dex_parse.c:275).  dex_guard_image() now rejects it.  (Build with
 * allocator_may_return_null=1, as the test script does.) */
static const uint8_t KNOWN_REPRO_OOM[0x70] = {
    [0x00] = 0x64, [0x01] = 0x65, [0x02] = 0x78, [0x03] = 0x0a,
    [0x04] = 0x30, [0x05] = 0x33, [0x06] = 0x35, [0x07] = 0x00,
    [0x24] = 0x70,                         /* header_size */
    [0x60] = 0x00, [0x61] = 0x00,          /* class_defs_size = 1<<30 */
    [0x62] = 0x00, [0x63] = 0x40,
    [0x64] = 0x70                          /* class_defs_off (irrelevant) */
};

_Static_assert(sizeof(KNOWN_REPRO_OOM) == 0x70,
               "known OOM reproducer must be 0x70");

/* Regression reproducer: type_ids_size=1 with type_ids_off far past EOF.
 * Before the guard, dex_parse() allocated the table then parse_dex_types()
 * called r32() at data + 0x7ffffff0 without a bounds check (originally
 * format_dex_parse.c:63, r32 at :6).  dex_guard_image() now rejects it.
 * A one-entry string table is present so malloc(0) behaviour cannot mask it. */
static const uint8_t KNOWN_REPRO_TYPE_OOB[0x80] = {
    [0x00] = 0x64, [0x01] = 0x65, [0x02] = 0x78, [0x03] = 0x0a,
    [0x04] = 0x30, [0x05] = 0x33, [0x06] = 0x35, [0x07] = 0x00,
    [0x20] = 0x80,                         /* file_size */
    [0x24] = 0x70,                         /* header_size */
    [0x38] = 0x01, [0x3c] = 0x70,          /* string_ids: 1 entry at 0x70 */
    [0x40] = 0x01,                         /* type_ids_size */
    [0x44] = 0xf0, [0x45] = 0xff,          /* type_ids_off = 0x7ffffff0 */
    [0x46] = 0xff, [0x47] = 0x7f,
    [0x70] = 0x74,                         /* string[0] -> 0x74 */
    [0x74] = 0x00, [0x75] = 0x00           /* empty MUTF-8 string */
};

_Static_assert(sizeof(KNOWN_REPRO_TYPE_OOB) == 0x80,
               "known table-OOB reproducer must be 0x80");

/* Regression reproducer: method_ids_size=1 with method_ids_off far past EOF.
 * Before the guard, parse_dex_methods() called r16/r32 at data + 0x7ffffff0
 * (format_dex_parse.c r16/r32), the most common fuzz finding. */
static const uint8_t KNOWN_REPRO_METHOD_OOB[0x90] = {
    [0x00] = 0x64, [0x01] = 0x65, [0x02] = 0x78, [0x03] = 0x0a,
    [0x04] = 0x30, [0x05] = 0x33, [0x06] = 0x35, [0x07] = 0x00,
    [0x20] = 0x90,                         /* file_size */
    [0x24] = 0x70,                         /* header_size */
    [0x38] = 0x01, [0x3c] = 0x70,          /* string_ids: 1 entry at 0x70 */
    [0x40] = 0x01, [0x44] = 0x78,          /* type_ids: 1 entry at 0x78 */
    [0x58] = 0x01,                         /* method_ids_size */
    [0x5c] = 0xf0, [0x5d] = 0xff,          /* method_ids_off = 0x7ffffff0 */
    [0x5e] = 0xff, [0x5f] = 0x7f,
    [0x70] = 0x80,                         /* string[0] -> 0x80 */
    [0x80] = 0x00, [0x81] = 0x00
};

_Static_assert(sizeof(KNOWN_REPRO_METHOD_OOB) == 0x90,
               "method table reproducer must be 0x90");

/* Regression reproducer: field_ids_size=1 with field_ids_off far past EOF;
 * the same r16/r32 path through parse_dex_fields(). */
static const uint8_t KNOWN_REPRO_FIELD_OOB[0x90] = {
    [0x00] = 0x64, [0x01] = 0x65, [0x02] = 0x78, [0x03] = 0x0a,
    [0x04] = 0x30, [0x05] = 0x33, [0x06] = 0x35, [0x07] = 0x00,
    [0x20] = 0x90,
    [0x24] = 0x70,
    [0x38] = 0x01, [0x3c] = 0x70,
    [0x40] = 0x01, [0x44] = 0x78,
    [0x50] = 0x01,                         /* field_ids_size */
    [0x54] = 0xf0, [0x55] = 0xff,          /* field_ids_off = 0x7ffffff0 */
    [0x56] = 0xff, [0x57] = 0x7f,
    [0x70] = 0x80,
    [0x80] = 0x00, [0x81] = 0x00
};

_Static_assert(sizeof(KNOWN_REPRO_FIELD_OOB) == 0x90,
               "field table reproducer must be 0x90");

/* Regression reproducer: class_defs_size=1 with class_defs_off far past EOF.
 * Before the guard, dex_parse() allocated ctx->classes and then read the
 * class_def_item at data + 0x7ffffff0. */
static const uint8_t KNOWN_REPRO_CLASS_OOB[0x90] = {
    [0x00] = 0x64, [0x01] = 0x65, [0x02] = 0x78, [0x03] = 0x0a,
    [0x04] = 0x30, [0x05] = 0x33, [0x06] = 0x35, [0x07] = 0x00,
    [0x20] = 0x90,
    [0x24] = 0x70,
    [0x38] = 0x01, [0x3c] = 0x70,
    [0x40] = 0x01, [0x44] = 0x78,
    [0x60] = 0x01,                         /* class_defs_size */
    [0x64] = 0xf0, [0x65] = 0xff,          /* class_defs_off = 0x7ffffff0 */
    [0x66] = 0xff, [0x67] = 0x7f,
    [0x70] = 0x80,
    [0x80] = 0x00, [0x81] = 0x00
};

_Static_assert(sizeof(KNOWN_REPRO_CLASS_OOB) == 0x90,
               "class table reproducer must be 0x90");

/* Regression reproducer: class_data_off points at the last byte, a ULEB128
 * continuation byte.  Before the guard, dex_read_uleb128() read past EOF
 * (and could shift by 35 on longer runs). */
static const uint8_t KNOWN_REPRO_CLASS_DATA_ULEB[0xa0] = {
    [0x00] = 0x64, [0x01] = 0x65, [0x02] = 0x78, [0x03] = 0x0a,
    [0x04] = 0x30, [0x05] = 0x33, [0x06] = 0x35, [0x07] = 0x00,
    [0x20] = 0xa0,
    [0x24] = 0x70,
    [0x38] = 0x01, [0x3c] = 0x70,          /* string_ids */
    [0x40] = 0x01, [0x44] = 0x7c,          /* type_ids */
    [0x60] = 0x01, [0x64] = 0x80,          /* class_defs at 0x80 */
    [0x70] = 0x78,                         /* string[0] -> 0x78 */
    [0x78] = 0x00, [0x79] = 0x00,
    [0x7c] = 0x00,                         /* type[0] -> string 0 */
    [0x88] = 0xff, [0x89] = 0xff, [0x8a] = 0xff, [0x8b] = 0xff,
    [0x90] = 0xff, [0x91] = 0xff, [0x92] = 0xff, [0x93] = 0xff,
    [0x98] = 0x9f,                         /* class_data_off = EOF-1 */
    [0x9f] = 0x80                          /* unterminated ULEB128 */
};

_Static_assert(sizeof(KNOWN_REPRO_CLASS_DATA_ULEB) == 0xa0,
               "class_data ULEB reproducer must be 0xa0");

/* ---- regression reproducer mode ---------------------------------------- */

static int run_repro(const char *tag, const char *where, const uint8_t *blob,
                     size_t size) {
    printf("regression reproducer[%s]: %s\n", tag, where);
    printf("size: %zu bytes\nhex: ", size);
    print_hex(blob, size);

    uint8_t *copy = malloc(size ? size : 1);
    if (!copy) fuzz_die("out of memory");
    if (size) memcpy(copy, blob, size);
    run_result r;
    run_isolated(copy, size, copy, size, 0, 0, 1, &r);
    free(copy);
    if (r.failed) {
        printf("regression[%s]: CRASH REPRODUCED (stage=%s, %s)\n",
               tag, stage_name(r.stage), r.summary);
        return 1;
    }
    printf("regression[%s]: cleanly rejected (parser guard present)\n", tag);
    return 0;
}

int repro_mode(void) {
    int fails = 0;
    fails += run_repro("string_ids-null",
                       "pre-guard format_dex_parse.c:49: parse_dex_strings() "
                       "dereferenced a NULL string_ids table",
                       KNOWN_REPRO, sizeof(KNOWN_REPRO));
    fails += run_repro("class-defs-oom",
                       "pre-guard format_dex_parse.c:275: dex_free() "
                       "dereferenced a NULL classes array after calloc()",
                       KNOWN_REPRO_OOM, sizeof(KNOWN_REPRO_OOM));
    fails += run_repro("type-ids-oob",
                       "pre-guard format_dex_parse.c:63: parse_dex_types() "
                       "read type_ids_off without a bounds check",
                       KNOWN_REPRO_TYPE_OOB, sizeof(KNOWN_REPRO_TYPE_OOB));
    fails += run_repro("method-ids-oob",
                       "pre-guard parse_dex_methods(): method_ids_off past EOF",
                       KNOWN_REPRO_METHOD_OOB, sizeof(KNOWN_REPRO_METHOD_OOB));
    fails += run_repro("field-ids-oob",
                       "pre-guard parse_dex_fields(): field_ids_off past EOF",
                       KNOWN_REPRO_FIELD_OOB, sizeof(KNOWN_REPRO_FIELD_OOB));
    fails += run_repro("class-defs-oob",
                       "pre-guard dex_parse(): class_defs_off past EOF",
                       KNOWN_REPRO_CLASS_OOB, sizeof(KNOWN_REPRO_CLASS_OOB));
    fails += run_repro("class-data-uleb",
                       "pre-guard parse_class_data(): unterminated ULEB128",
                       KNOWN_REPRO_CLASS_DATA_ULEB,
                       sizeof(KNOWN_REPRO_CLASS_DATA_ULEB));
    return fails ? 1 : 0;
}
