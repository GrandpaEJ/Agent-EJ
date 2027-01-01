#ifndef JCF_RD_H
#define JCF_RD_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    const uint8_t *p;
    size_t n, pos;
    int bad;
} jcf_rd;

static inline uint8_t jcf_r1(jcf_rd *r)
{
    if (r->pos + 1 > r->n) { r->bad = 1; return 0; }
    return r->p[r->pos++];
}

static inline uint16_t jcf_r2(jcf_rd *r)
{
    uint16_t v = (uint16_t)(jcf_r1(r) << 8);
    return (uint16_t)(v | jcf_r1(r));
}

static inline uint32_t jcf_r4(jcf_rd *r)
{
    uint32_t v = (uint32_t)jcf_r2(r) << 16;
    return v | jcf_r2(r);
}

static inline uint64_t jcf_r8(jcf_rd *r)
{
    uint64_t v = (uint64_t)jcf_r4(r) << 32;
    return v | jcf_r4(r);
}

#endif
