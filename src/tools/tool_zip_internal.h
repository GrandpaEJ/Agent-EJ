#ifndef TOOL_ZIP_INTERNAL_H
#define TOOL_ZIP_INTERNAL_H

#include "formats.h"
#include "cJSON.h"
#include <stddef.h>
#include <stdint.h>

/* Per-entry decompression is bounded so a crafted archive cannot exhaust RAM.
 * Entries above the limit are reported as bad/skipped by zip_test/extract. */
#define ZIP_MAX_UNCOMPRESSED (1024ULL * 1024ULL * 1024ULL)

/* EOCD view. comment points into the archive map (not NUL terminated). */
typedef struct {
    size_t eocd_offset;
    uint32_t cd_offset;
    uint32_t cd_size;
    uint16_t comment_len;
    const char *comment;
    int zip64;
} zip_meta_t;

int zip_meta_scan(zip_archive *za, zip_meta_t *m);

/* Streaming central-directory iterator: no per-entry table is allocated. */
typedef struct {
    zip_archive *za;
    uint32_t off;
} zip_cd_iter;

void zip_cd_iter_init(zip_cd_iter *it, zip_archive *za, uint32_t cd_offset);
int zip_cd_next(zip_cd_iter *it, uint32_t *flags, uint32_t *attrs);

/* Decode one regular entry into a malloc'd buffer.  Returns 0, -1 malformed or
 * unsupported method, -2 larger than ZIP_MAX_UNCOMPRESSED, -3 out of memory,
 * -4 encrypted.  On success *out is malloc'd (caller frees) and *crc is the
 * CRC-32 of the decoded bytes. */
int zip_entry_decode(zip_archive *za, int index, uint8_t **out,
                     size_t *out_len, uint32_t *crc);

uint32_t zip_crc32(const void *buf, size_t len);

/* 1 for an absolute, drive-letter, backslash or ".." path. */
int zip_name_unsafe(const char *name);

/* Join root/name after removing `strip` leading components.  Returns 1 when a
 * path was produced, 0 when stripping consumed the whole name, -1 when the
 * name is unsafe or the result does not fit. */
int zip_path_join(const char *root, const char *name, int strip,
                  char *out, size_t cap);

/* mkdir -p; newly created directories get `mode` exactly. */
int zip_mkdirs(const char *path, unsigned mode);
int zip_path_inside(const char *dir, const char *out);

/* Write size bytes via a same-directory temp file, then link/rename into place.
 * Returns 0, -1 on any failure (the temp file is removed). */
int zip_write_atomic(const char *path, const uint8_t *data, size_t size,
                     int overwrite);

int zip_entry_dir(zip_archive *za, int index, uint32_t attrs);
int zip_entry_symlink(uint32_t attrs);

/* Add every regular file below root in deterministic sorted order, skipping
 * symlinks and other non-regular entries. */
typedef struct {
    size_t added;
    size_t skipped;
    uint64_t bytes;
} zip_add_stats;

int zip_add_tree(zip_writer *zw, const char *root, int compress, int align,
                 zip_add_stats *st);

const char *zip_arg_str(cJSON *args, const char *key);
int zip_arg_int(cJSON *args, const char *key, int def);
char *zip_json_take(cJSON *o);
char *zip_json_error(const char *fmt, ...);

#endif
