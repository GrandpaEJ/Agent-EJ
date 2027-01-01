#include "cf_buf.h"
#include <stdlib.h>
#include <string.h>

void cf_buf_free(cf_buf *b)
{
    if (!b) return;
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

int cf_buf_reserve(cf_buf *b, size_t extra)
{
    if (b->len + extra <= b->cap) return 0;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + extra) cap *= 2;
    uint8_t *p = realloc(b->data, cap);
    if (!p) return -1;
    b->data = p;
    b->cap = cap;
    return 0;
}

int cf_buf_u1(cf_buf *b, uint8_t v)
{
    if (cf_buf_reserve(b, 1) != 0) return -1;
    b->data[b->len++] = v;
    return 0;
}

int cf_buf_u2(cf_buf *b, uint16_t v)
{
    if (cf_buf_reserve(b, 2) != 0) return -1;
    b->data[b->len++] = (uint8_t)(v >> 8);
    b->data[b->len++] = (uint8_t)(v & 0xFF);
    return 0;
}

int cf_buf_u4(cf_buf *b, uint32_t v)
{
    if (cf_buf_reserve(b, 4) != 0) return -1;
    b->data[b->len++] = (uint8_t)(v >> 24);
    b->data[b->len++] = (uint8_t)(v >> 16);
    b->data[b->len++] = (uint8_t)(v >> 8);
    b->data[b->len++] = (uint8_t)(v & 0xFF);
    return 0;
}

int cf_buf_u8(cf_buf *b, uint64_t v)
{
    if (cf_buf_u4(b, (uint32_t)(v >> 32)) != 0) return -1;
    return cf_buf_u4(b, (uint32_t)(v & 0xFFFFFFFFu));
}

int cf_buf_bytes(cf_buf *b, const void *p, size_t n)
{
    if (n == 0) return 0;
    if (cf_buf_reserve(b, n) != 0) return -1;
    memcpy(b->data + b->len, p, n);
    b->len += n;
    return 0;
}

int cf_buf_patch_u2(cf_buf *b, size_t off, uint16_t v)
{
    if (off + 2 > b->len) return -1;
    b->data[off] = (uint8_t)(v >> 8);
    b->data[off + 1] = (uint8_t)(v & 0xFF);
    return 0;
}

int cf_buf_patch_u4(cf_buf *b, size_t off, uint32_t v)
{
    if (off + 4 > b->len) return -1;
    b->data[off] = (uint8_t)(v >> 24);
    b->data[off + 1] = (uint8_t)(v >> 16);
    b->data[off + 2] = (uint8_t)(v >> 8);
    b->data[off + 3] = (uint8_t)(v & 0xFF);
    return 0;
}
