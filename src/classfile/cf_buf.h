#ifndef CF_BUF_H
#define CF_BUF_H

#include <stddef.h>
#include <stdint.h>

/* Growable byte buffer with big-endian JVM writers. */
typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} cf_buf;

void cf_buf_free(cf_buf *b);
int cf_buf_reserve(cf_buf *b, size_t extra);
int cf_buf_u1(cf_buf *b, uint8_t v);
int cf_buf_u2(cf_buf *b, uint16_t v);
int cf_buf_u4(cf_buf *b, uint32_t v);
int cf_buf_u8(cf_buf *b, uint64_t v);
int cf_buf_bytes(cf_buf *b, const void *p, size_t n);
int cf_buf_patch_u2(cf_buf *b, size_t off, uint16_t v);
int cf_buf_patch_u4(cf_buf *b, size_t off, uint32_t v);

#endif
