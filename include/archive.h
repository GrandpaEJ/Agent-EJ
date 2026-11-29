#ifndef ARCHIVE_H
#define ARCHIVE_H

#include <stddef.h>
#include <stdint.h>

/* MT-style archive support beyond ZIP: TAR (ustar, PAX, GNU long names) and
 * GZIP (multi-member).  Zero dependencies, caller owns every malloc'd result.
 * RAR/7z/XZ are intentionally out of scope.
 *
 * GZIP is a container with one stream, not a directory tree, so archive_open()
 * exposes a GZIP file as one synthetic entry named "<basename>.out" whose
 * extraction is the decompressed payload.  A .tar.gz is therefore detected as
 * GZIP; decompress it first (gzip_decompress_file) and open the .tar to list
 * its members.
 *
 * Limits: RAR/7z/XZ/BZIP2 are out of scope; TAR sparse files and device nodes
 * are skipped; hard links are listed but not materialised; PAX global (g)
 * path/size values apply to the next member; extracted paths longer than 4096
 * bytes are skipped.  ZIP symlink metadata is not exposed by the ZIP reader,
 * so a ZIP symlink entry becomes a small regular file holding its target. */

typedef enum {
    ARCHIVE_ZIP,
    ARCHIVE_TAR,
    ARCHIVE_GZIP,
    ARCHIVE_UNKNOWN
} archive_kind;

/* Default ceiling for one decompressed GZIP stream set (1 GiB). */
#define ARCHIVE_GZIP_MAX_OUT ((size_t)1024 * 1024 * 1024)
/* Default ceiling for one TAR member that is extracted to memory. */
#define ARCHIVE_MAX_ENTRY ((size_t)1024 * 1024 * 1024)

/* Detect by content (magic/checksum), not by file extension.  Returns
 * ARCHIVE_UNKNOWN when the file is missing, unreadable or unrecognised. */
archive_kind archive_detect(const char *path);

typedef struct archive_ctx archive_ctx;

/* Open ZIP, TAR or GZIP transparently.  NULL when the file is unreadable, its
 * format is unsupported (RAR/7z) or its headers are invalid. */
archive_ctx *archive_open(const char *path);
void archive_close(archive_ctx *a);

int archive_count(const archive_ctx *a);
/* Borrowed pointers valid until archive_close().  NULL/0 when out of range. */
const char *archive_entry_name(const archive_ctx *a, int i);
size_t archive_entry_size(const archive_ctx *a, int i);
int archive_entry_is_dir(const archive_ctx *a, int i);

/* Decode one entry into a malloc'd buffer; *out_size receives its length.
 * Directories and empty files return a non-NULL 1-byte buffer (size 0), TAR
 * symlink/hardlink entries return their target text, and NULL means error
 * (bad index, corrupt data, size above ARCHIVE_MAX_ENTRY).  Caller frees. */
void *archive_extract_entry(archive_ctx *a, int i, size_t *out_size);

/* Extract every safe entry below out_dir.  Names are validated (no absolute
 * paths, "..", drive letters or backslashes), symlinks must stay inside the
 * tree, parent symlinks are never followed, files are 0600 and directories
 * 0700.  Existing files are skipped.  Returns 0 when out_dir is usable (unsafe
 * entries are skipped, not fatal), -1 when it cannot be created. */
int archive_extract_all(archive_ctx *a, const char *out_dir);

/* Create a deterministic ustar archive of dir: contents sorted by name, mtime
 * and uid/gid 0, files 0600, directories 0700.  Long paths use GNU long-name
 * records.  gzip != 0 writes a gzip-compressed .tar.gz.  Refuses an output
 * path inside dir; an existing output is replaced.  Returns 0, -1 on error
 * (partial output is removed). */
int tar_create(const char *dir, const char *out_tar, int gzip);

/* gzip_compress_file: one gzip member, mtime 0, no name, OS=255.
 * gzip_decompress_file: accepts concatenated members, validates every member's
 * CRC-32 and ISIZE, and writes at most max_out bytes (0 => 1 GiB).
 * Both write atomically (same-directory temp + rename), mode 0600; an existing
 * output is replaced. */
int gzip_compress_file(const char *in, const char *out);
int gzip_decompress_file(const char *in, const char *out, size_t max_out);

/* -------------------------------------------------------------------------
 * Internal backend surface.  format_archive.c drives these; tools and JNI
 * code should use the API above.
 * ------------------------------------------------------------------------- */

typedef struct tar_archive tar_archive;
/* Shared extraction statistics for the tool wrapper. */
typedef struct {
    int files;
    int dirs;
    int skipped;
    int unsafe;
    size_t bytes;
} archive_extract_stats;

/* Borrowed, read-only mapping; the caller keeps data alive while t is open. */
tar_archive *tar_new(const uint8_t *data, size_t size);
int tar_add_entry(tar_archive *t, const char *name, const char *link,
                  size_t size, size_t off, unsigned char type, int dir);
tar_archive *tar_open_mem(const uint8_t *data, size_t size);
void tar_close(tar_archive *t);
int tar_entry_count(const tar_archive *t);
const char *tar_entry_name(const tar_archive *t, int i);
size_t tar_entry_size(const tar_archive *t, int i);
int tar_entry_dir(const tar_archive *t, int i);
/* Same ownership rules as archive_extract_entry(). */
void *tar_entry_data(const tar_archive *t, int i, size_t *out_size);
int tar_extract_all(const tar_archive *t, const char *out_dir, int overwrite,
                    archive_extract_stats *st);

/* 1 when the 512-byte block has a valid tar checksum. */
int archive_tar_header_ok(const uint8_t *h, size_t size);

/* Decompressed size of a (possibly multi-member) gzip stream, <= max_out.
 * SIZE_MAX on malformed input, a bad header/trailer or a size over the cap.
 * This is a structural scan: CRC-32 is checked by gzip_stream_decode(),
 * gzip_decompress_file() and archive_extract_entry(), not here. */
size_t gzip_stream_size(const uint8_t *data, size_t size, size_t max_out);
/* Find the byte length of one raw deflate stream by walking its blocks
 * (stored/fixed/dynamic) without producing output.  Used to split concatenated
 * gzip members before handing each stream to zip_inflate_capped(). */
int gzip_deflate_end(const uint8_t *data, size_t size, size_t *consumed);
/* malloc'd concatenation of every member; NULL on malformed input, CRC/ISIZE
 * mismatch, OOM or a size over max_out.  Empty output yields a 1-byte buffer. */
void *gzip_stream_decode(const uint8_t *data, size_t size, size_t max_out,
                         size_t *out_size);

int archive_extract_all_stats(archive_ctx *a, const char *out_dir, int overwrite,
                              archive_extract_stats *st);

/* Low-level helpers shared by the format modules.  Return 0 on success, -1 on
 * an I/O/OOM error and -2 for an unsafe name/target. */
int archive_fs_write(const char *root, const char *rel, const void *data,
                     size_t size, int overwrite);
int archive_fs_mkdir(const char *root, const char *rel);
int archive_fs_symlink(const char *root, const char *rel, const char *target,
                       int overwrite);
int archive_mkdirs(const char *path, unsigned mode);

int archive_map_file(const char *path, uint8_t **data, size_t *size);
void archive_unmap_file(uint8_t *data, size_t size);
int archive_write_atomic(const char *path, const void *data, size_t size);

uint32_t archive_crc32(const void *data, size_t size);

#endif
