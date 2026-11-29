/*
 * fileutil.h — native file utilities for Agent EJ.
 *
 * Small, allocation-aware helpers used by the fileutil tool family: hashing,
 * batch renaming, permission changes, duplicate discovery, disk usage and
 * split/join.  Everything is C11 + POSIX, stat/lstat based (symlinks are never
 * followed during walks) and uses streaming I/O so large files are never
 * loaded into memory.
 */
#ifndef FILEUTIL_H
#define FILEUTIL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ hashes */
#define FU_HASH_MD5    0x01u
#define FU_HASH_SHA1   0x02u
#define FU_HASH_SHA256 0x04u
#define FU_HASH_CRC32  0x08u
#define FU_HASH_ALL    (FU_HASH_MD5 | FU_HASH_SHA1 | FU_HASH_SHA256 | FU_HASH_CRC32)

/* Enough room for "md5=… sha1=… sha256=… crc32=…" plus NUL. */
#define FU_HASH_TEXT_MAX 256

typedef struct {
    uint32_t state[4];   /* chaining state */
    uint64_t bytes;      /* bytes consumed (length is bytes * 8) */
    uint8_t  buf[64];    /* partial block */
    size_t   fill;       /* bytes currently in buf */
} md5_ctx;

/* RFC 1321 MD5: streaming and one-shot.  md5_hex() writes 32 hex chars + NUL. */
void md5_init(md5_ctx *ctx);
void md5_update(md5_ctx *ctx, const void *data, size_t len);
void md5_final(md5_ctx *ctx, uint8_t out[16]);
void md5(const void *data, size_t len, uint8_t out[16]);
void md5_hex(const uint8_t digest[16], char out[33]);

/*
 * Hash a regular file without loading it.  Refuses symlinks and non-regular
 * files.  `algos` is a FU_HASH_* mask.  On success writes space-separated
 * "name=hex" tokens (md5, sha1, sha256, crc32 order) into out and returns 0.
 * Returns -1 on bad arguments, an unreadable read or when the output does not
 * fit.
 */
int hash_file(const char *path, unsigned algos, char *out, size_t cap);

/* ------------------------------------------------------------- batch rename */
typedef struct {
    uint64_t scanned;   /* directory entries examined */
    uint64_t matched;   /* entries whose generated name differs */
    uint64_t renamed;   /* successfully renamed (or planned for a dry run) */
    uint64_t skipped;   /* directories, symlinks, unchanged names */
    uint64_t failed;    /* invalid names, collisions, I/O failures */
} fu_rename_stats;

/*
 * Rename regular files under `dir` (direct children, or the whole tree when
 * `recursive` is non-zero; directories themselves are only descended into).
 * `pattern` is a literal string replaced by `replacement` in each base name;
 * `prefix`/`suffix` wrap the result.  `%d` / `%0Nd` in the composed name is
 * replaced by a counter starting at `start` (files are processed in sorted
 * name order per directory).  Renames are two-phase: sources first move to
 * unique temporary names, then to their targets.  A batch is skipped without
 * changes if a target already exists (including one that is another source)
 * or two targets collide.  `dry_run` reports the plan without touching disk.
 *
 * On success *report_json receives a caller-owned JSON object (free with
 * free()); the function returns 0 even when individual entries failed.
 * Invalid arguments or an unreadable root return -1 and leave *report_json
 * NULL (the tool wrapper turns that into an error object).
 */
int batch_rename(const char *dir, const char *pattern, const char *replacement,
                 const char *prefix, const char *suffix, int start,
                 int dry_run, int recursive, fu_rename_stats *stats,
                 char **report_json);

/* --------------------------------------------------------------- ownership */
typedef struct {
    uint64_t changed;   /* successful chmod/lchown calls */
    uint64_t failed;    /* calls that returned an error */
    uint64_t skipped;   /* entries intentionally not changed (symlinks/chmod) */
} fu_perm_stats;

/* numeric mode is masked with 07777; recursive walks never follow symlinks */
int chmod_path(const char *path, unsigned mode, int recursive, fu_perm_stats *stats);
/* uid/gid of -1 leaves that id unchanged; lchown is used for symlinks */
int chown_path(const char *path, long uid, long gid, int recursive, fu_perm_stats *stats);

/* --------------------------------------------------------------- duplicates */
/*
 * Find byte-identical regular files at or above `min_size` under `root`.
 * Files are grouped by size first, then only candidates are SHA-256 hashed.
 * Symlinks are ignored and hard links to an already-seen inode are skipped.
 * At most `max_files` (0 => 10000, hard cap 200000) candidates are kept.
 * *json receives a caller-owned report; returns 0 on success.
 */
int find_duplicates(const char *root, uint64_t min_size, size_t max_files, char **json);

/* --------------------------------------------------------------- disk usage */
/*
 * Apparent-size directory usage.  `depth` limits which directories are
 * reported (0 = root only); deeper files are still counted in ancestors.
 * `limit` is the size of the "top" array (clamped to 1..1000).  Symlinks are
 * never followed and traversal stops at the internal entry cap.
 */
int disk_usage(const char *root, int depth, int limit, char **json);

/* --------------------------------------------------------------- split/join */
/*
 * Parts are named "<out_prefix>.partNNN" (NNN starts at 001; width grows past
 * 999).  Files are streamed in 64 KiB blocks.  split_file() refuses to
 * overwrite an existing part and removes the parts it created on failure;
 * join_file() refuses to overwrite `out`.  `parts`/`bytes` are optional
 * outputs.  `err` may be NULL.
 */
int split_file(const char *path, const char *out_prefix, uint64_t chunk_size,
               unsigned *parts, uint64_t *bytes, char *err, size_t errcap);
int join_file(const char *prefix, const char *out, unsigned parts,
              uint64_t *bytes, char *err, size_t errcap);

/* ------------------------------------------------------------------ internal */
/* Minimal growable JSON writer shared by the fileutil translation units. */
typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
    int    oom;
} fu_json;

void  fu_json_init(fu_json *j);
void  fu_json_free(fu_json *j);
void  fu_json_add(fu_json *j, const char *s);
void  fu_json_num(fu_json *j, uint64_t v);
void  fu_json_str(fu_json *j, const char *s);
char *fu_json_take(fu_json *j);   /* caller owns; NULL on OOM */

/* ------------------------------------------------------------- tool wrappers */
/* Declared here because the shared tools header is not part of this change.
 * Register these in tools_execute_ext() with the lines listed in the report. */
struct cJSON;
char *execute_hash_file(struct cJSON *args);
char *execute_batch_rename(struct cJSON *args);
char *execute_chmod_path(struct cJSON *args);
char *execute_chown_path(struct cJSON *args);
char *execute_find_duplicates(struct cJSON *args);
char *execute_disk_usage(struct cJSON *args);
char *execute_split_file(struct cJSON *args);
char *execute_join_file(struct cJSON *args);

#ifdef __cplusplus
}
#endif

#endif /* FILEUTIL_H */
