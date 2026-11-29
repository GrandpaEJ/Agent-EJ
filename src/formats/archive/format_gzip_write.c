/* GZIP writer: one deterministic member (mtime 0, no name, OS=255) around the
 * existing raw deflate encoder, with CRC-32 and ISIZE in the trailer. */
#include "archive.h"
#include "../zip/format_zip_internal.h"

#include <stdlib.h>
#include <string.h>

int gzip_compress_file(const char *in_path, const char *out_path) {
    if (!in_path || !out_path) return -1;
    uint8_t *src = NULL;
    size_t n = 0;
    if (archive_map_file(in_path, &src, &n) != 0) return -1;
    const uint8_t *plain = src;
    if (!plain) plain = (const uint8_t *)"";
    size_t clen = 0;
    uint8_t *comp = zip_deflate(plain, n, &clen);
    if (!comp || clen > SIZE_MAX - 18) {
        free(comp);
        archive_unmap_file(src, n);
        return -1;
    }
    uint8_t *gz = malloc(clen + 18);
    if (!gz) {
        free(comp);
        archive_unmap_file(src, n);
        return -1;
    }
    static const uint8_t hdr[10] = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 255};
    memcpy(gz, hdr, sizeof(hdr));
    memcpy(gz + 10, comp, clen);
    uint32_t crc = archive_crc32(plain, n);
    uint32_t isize = (uint32_t)n;
    for (int i = 0; i < 4; i++) {
        gz[10 + clen + i] = (uint8_t)(crc >> (8 * i));
        gz[14 + clen + i] = (uint8_t)(isize >> (8 * i));
    }
    int r = archive_write_atomic(out_path, gz, clen + 18);
    free(gz);
    free(comp);
    archive_unmap_file(src, n);
    return r;
}
