/* Embedded AXML/ARSC reproducers for bugs this harness found.  They must now
 * be rejected without an ASan/UBSan diagnostic. */
#define _POSIX_C_SOURCE 200809L

#include "fuzz_axml_arsc_internal.h"

#include "formats.h"

#include <stdlib.h>
#include <string.h>

/* 36 bytes: root + a 28-byte string pool that claims one string but has no
 * offset table.  axml_parse_strpool() reads the first offset at file offset 36
 * (format_axml_strings.c:107). */
static const uint8_t axml_repro[] = {
    0x03, 0x00, 0x08, 0x00, 0x24, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x1c, 0x00, 0x1c, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00
};

/* 16 bytes: root + an 8-byte END_ELEMENT chunk.  axml_parse() reads the
 * line/ns/name fields at chunk+8..+23 (format_axml_parse.c:141). */
static const uint8_t axml_chunk_repro[] = {
    0x03, 0x00, 0x08, 0x00, 0x10, 0x00, 0x00, 0x00,
    0x03, 0x01, 0x08, 0x00, 0x08, 0x00, 0x00, 0x00
};

/* 20 bytes: root + an 8-byte package chunk.  arsc_parse() reads the package
 * id at file offset 20 (format_arsc_parse.c:66) before checking the size. */
static const uint8_t arsc_repro[] = {
    0x02, 0x00, 0x0c, 0x00, 0x14, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00,
    0x00, 0x02, 0x08, 0x00, 0x08, 0x00, 0x00, 0x00
};

/* 20 bytes: root + an 8-byte string pool chunk.  arsc_parse() reads
 * string_count at chunk+8 (format_arsc_parse.c:56). */
static const uint8_t arsc_pool_repro[] = {
    0x02, 0x00, 0x0c, 0x00, 0x14, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x08, 0x00, 0x08, 0x00, 0x00, 0x00
};

/* 40 bytes: root + a 28-byte global string pool with one string and no offset
 * table.  arsc_model_load() reads the first offset at chunk+28
 * (format_arsc_pool.c:12, via format_arsc_load.c:171). */
static const uint8_t arsc_global_repro[] = {
    0x02, 0x00, 0x0c, 0x00, 0x28, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x1c, 0x00, 0x1c, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x1c, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00
};

/* ------------------------------------------------------------------ */
/* embedded reproducers                                                */
/* ------------------------------------------------------------------ */

static void repro_arsc_model(void) {
    uint8_t buf[328];
    memset(buf, 0, sizeof(buf));
    size_t pkg = 12;
    /* Root ResTable_header. */
    buf[0] = 0x02; buf[1] = 0x00;
    buf[2] = 0x0c; buf[3] = 0x00;
    buf[4] = 0x48; buf[5] = 0x01; /* 328 */
    buf[8] = 0x01; /* package count */
    /* ResTable_package: 288-byte header + a 28-byte string pool header. */
    buf[pkg + 0] = 0x00; buf[pkg + 1] = 0x02;
    buf[pkg + 2] = 0x20; buf[pkg + 3] = 0x01; /* header size 288 */
    buf[pkg + 4] = 0x3c; buf[pkg + 5] = 0x01; /* package size 316 */
    buf[pkg + 8] = 0x7f; /* package id */
    /* typeStrings = 288, keyStrings = 288 (both point at the bad pool). */
    buf[pkg + 268] = 0x20; buf[pkg + 269] = 0x01;
    buf[pkg + 276] = 0x20; buf[pkg + 277] = 0x01;
    /* String pool header at pkg+288: one string, stringsStart 28, no data. */
    size_t pool = pkg + 288;
    buf[pool + 0] = 0x01; buf[pool + 1] = 0x00;
    buf[pool + 2] = 0x1c; buf[pool + 3] = 0x00;
    buf[pool + 4] = 0x1c; /* chunk size 28 */
    buf[pool + 8] = 0x01; /* string count 1 */
    buf[pool + 20] = 0x1c; /* stringsStart 28 -> offset table at EOF */

    fprintf(stderr,
            "[repro arsc-model] %zu bytes; arsc_tr_open() reads the first "
            "string offset past the image (format_arsc_pool.c:12)\n",
            sizeof(buf));
    arsc_tr *tr = arsc_tr_open(buf, sizeof(buf));
    if (tr) {
        char *loc = arsc_tr_locales(tr);
        free(loc);
        arsc_tr_free(tr);
    }
    fprintf(stderr, "[repro arsc-model] survived (no ASan/UBSan error)\n");
}

void run_repro(const char *which) {
    if (strcmp(which, "axml") == 0) {
        fprintf(stderr,
                "[repro axml] %zu bytes; axml_parse() reads past the string "
                "pool offset table (format_axml_strings.c:107)\n",
                sizeof(axml_repro));
        blob b = blob_from(axml_repro, sizeof(axml_repro));
        axml_ctx *ctx = axml_parse(b.p, b.n);
        if (ctx) axml_free(ctx);
        blob_free(&b);
        fprintf(stderr, "[repro axml] survived (no ASan/UBSan error)\n");
    } else if (strcmp(which, "axml-chunk") == 0) {
        fprintf(stderr,
                "[repro axml-chunk] %zu bytes; axml_parse() reads 16 bytes "
                "past an 8-byte END_ELEMENT chunk (format_axml_parse.c:141)\n",
                sizeof(axml_chunk_repro));
        blob b = blob_from(axml_chunk_repro, sizeof(axml_chunk_repro));
        axml_ctx *ctx = axml_parse(b.p, b.n);
        if (ctx) axml_free(ctx);
        blob_free(&b);
        fprintf(stderr, "[repro axml-chunk] survived (no ASan/UBSan error)\n");
    } else if (strcmp(which, "arsc") == 0) {
        fprintf(stderr,
                "[repro arsc] %zu bytes; arsc_parse() reads the package id "
                "past the chunk (format_arsc_parse.c:66)\n",
                sizeof(arsc_repro));
        blob b = blob_from(arsc_repro, sizeof(arsc_repro));
        arsc_ctx *ctx = arsc_parse(b.p, b.n);
        if (ctx) arsc_free(ctx);
        blob_free(&b);
        fprintf(stderr, "[repro arsc] survived (no ASan/UBSan error)\n");
    } else if (strcmp(which, "arsc-pool") == 0) {
        fprintf(stderr,
                "[repro arsc-pool] %zu bytes; arsc_parse() reads the string "
                "count past an 8-byte pool chunk (format_arsc_parse.c:56)\n",
                sizeof(arsc_pool_repro));
        blob b = blob_from(arsc_pool_repro, sizeof(arsc_pool_repro));
        arsc_ctx *ctx = arsc_parse(b.p, b.n);
        if (ctx) arsc_free(ctx);
        blob_free(&b);
        fprintf(stderr, "[repro arsc-pool] survived (no ASan/UBSan error)\n");
    } else if (strcmp(which, "arsc-global") == 0) {
        fprintf(stderr,
                "[repro arsc-global] %zu bytes; arsc_tr_open() reads the "
                "global pool offset past the image (format_arsc_pool.c:12)\n",
                sizeof(arsc_global_repro));
        blob b = blob_from(arsc_global_repro, sizeof(arsc_global_repro));
        arsc_tr *tr = arsc_tr_open(b.p, b.n);
        if (tr) {
            char *loc = arsc_tr_locales(tr);
            free(loc);
            arsc_tr_free(tr);
        }
        blob_free(&b);
        fprintf(stderr, "[repro arsc-global] survived (no ASan/UBSan error)\n");
    } else if (strcmp(which, "arsc-model") == 0) {
        repro_arsc_model();
    } else {
        die("unknown reproducer '%s' (want axml, axml-chunk, arsc, arsc-pool, "
            "arsc-global or arsc-model)", which);
    }
}
