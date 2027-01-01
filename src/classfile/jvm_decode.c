#include "jcf_read.h"
#include <stdlib.h>
#include <string.h>

static int32_t s1(const uint8_t *p) { return (int8_t)p[0]; }
static int32_t s2(const uint8_t *p) { return (int16_t)((p[0] << 8) | p[1]); }
static uint32_t u2(const uint8_t *p) { return (uint32_t)((p[0] << 8) | p[1]); }
static int32_t s4(const uint8_t *p)
{
    return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                     ((uint32_t)p[2] << 8) | p[3]);
}

static int push_insn(jvm_insn_list *l, const jvm_insn *in)
{
    if (l->count >= l->cap) {
        uint32_t cap = l->cap ? l->cap * 2 : 64;
        jvm_insn *v = realloc(l->v, cap * sizeof(*v));
        if (!v) return -1;
        l->v = v;
        l->cap = cap;
    }
    l->v[l->count++] = *in;
    return 0;
}

/* Reads padding to the 4-byte boundary relative to code start. */
static uint32_t align4(uint32_t off) { return (off + 3u) & ~3u; }

static int decode_switch(const uint8_t *code, uint32_t len, uint32_t off, jvm_insn *in)
{
    uint32_t p = align4(off + 1);
    if (p + 8 > len) return -1;
    in->def = off + s4(code + p);
    p += 4;
    if (in->op == 0xaa) { /* tableswitch */
        if (p + 8 > len) return -1;
        int32_t low = s4(code + p), high = s4(code + p + 4);
        p += 8;
        if (high < low || (uint64_t)(high - low) > 65536) return -1;
        in->imm = low;
        in->imm2 = high;
        in->npairs = (uint32_t)(high - low + 1);
        if (p + (uint64_t)in->npairs * 4 > len) return -1;
        in->targets = malloc(in->npairs * sizeof(int32_t));
        if (!in->targets) return -1;
        for (uint32_t i = 0; i < in->npairs; i++)
            in->targets[i] = off + s4(code + p + i * 4);
        in->len = (uint8_t)(p + in->npairs * 4 - off > 255 ? 255 : p + in->npairs * 4 - off);
        return 0;
    }
    int32_t np = s4(code + p);
    p += 4;
    if (np < 0 || np > 65536 || p + (uint64_t)np * 8 > len) return -1;
    in->npairs = (uint32_t)np;
    in->keys = malloc((in->npairs ? in->npairs : 1) * sizeof(int32_t));
    in->targets = malloc((in->npairs ? in->npairs : 1) * sizeof(int32_t));
    if (!in->keys || !in->targets) return -1;
    for (uint32_t i = 0; i < in->npairs; i++) {
        in->keys[i] = s4(code + p + i * 8);
        in->targets[i] = off + s4(code + p + i * 8 + 4);
    }
    uint32_t total = p + in->npairs * 8 - off;
    in->len = (uint8_t)(total > 255 ? 255 : total);
    return 0;
}

int jvm_decode_all(const uint8_t *code, uint32_t len, jvm_insn_list *out)
{
    memset(out, 0, sizeof(*out));
    uint32_t off = 0;
    while (off < len) {
        jvm_insn in;
        memset(&in, 0, sizeof(in));
        in.off = off;
        in.op = code[off];
        uint8_t op = in.op;
        uint8_t l = 1;
        if (op == 0x10) { l = 2; in.imm = s1(code + off + 1); }
        else if (op == 0x11) { l = 3; in.imm = s2(code + off + 1); }
        else if (op == 0x12) { l = 2; in.imm = code[off + 1]; }
        else if (op == 0x13 || op == 0x14) { l = 3; in.imm = (int32_t)u2(code + off + 1); }
        else if ((op >= 0x15 && op <= 0x19) || (op >= 0x36 && op <= 0x3a)) {
            l = 2; in.imm = code[off + 1];
        } else if (op == 0x84) {
            l = 3; in.imm = code[off + 1]; in.imm2 = s1(code + off + 2);
        } else if ((op >= 0x99 && op <= 0xa8) || op == 0xc6 || op == 0xc7) {
            l = 3; in.imm = off + s2(code + off + 1);
        } else if (op == 0xc8) {
            l = 5; in.imm = off + s4(code + off + 1);
        } else if (op == 0xaa || op == 0xab) {
            if (decode_switch(code, len, off, &in) != 0) goto bad;
            l = in.len;
        } else if (op == 0xb2 || op == 0xb3 || op == 0xb4 || op == 0xb5 ||
                   op == 0xb6 || op == 0xb7 || op == 0xb8) {
            l = 3; in.imm = (int32_t)u2(code + off + 1);
        } else if (op == 0xb9 || op == 0xba) {
            l = 5; in.imm = (int32_t)u2(code + off + 1);
        } else if (op == 0xbb || op == 0xbd || op == 0xc0 || op == 0xc1) {
            l = 3; in.imm = (int32_t)u2(code + off + 1);
        } else if (op == 0xbc) {
            l = 2; in.imm = code[off + 1];
        } else if (op == 0xc5) {
            l = 4; in.imm = (int32_t)u2(code + off + 1); in.imm2 = code[off + 3];
        } else if (op == 0xc4) { /* wide */
            if (off + 2 > len) goto bad;
            uint8_t sub = code[off + 1];
            in.op = sub; /* remember real opcode for the emitter */
            if (sub == 0x84) {
                l = 6; in.imm = (int32_t)u2(code + off + 2); in.imm2 = s2(code + off + 4);
            } else {
                l = 4; in.imm = (int32_t)u2(code + off + 2);
            }
            if (off + l > len) goto bad;
            in.len = l;
            if (push_insn(out, &in) != 0) goto bad;
            off += l;
            continue;
        } else if (op == 0xc9 || op == 0xca) {
            l = 5; in.imm = off + s4(code + off + 1);
        }
        if (off + l > len) goto bad;
        in.len = l;
        if (push_insn(out, &in) != 0) goto bad;
        off += l;
    }
    return 0;
bad:
    jvm_insn_list_free(out);
    return -1;
}

void jvm_insn_list_free(jvm_insn_list *l)
{
    if (!l) return;
    for (uint32_t i = 0; i < l->count; i++) {
        free(l->v[i].keys);
        free(l->v[i].targets);
    }
    free(l->v);
    memset(l, 0, sizeof(*l));
}

int jvm_find_insn(const jvm_insn_list *l, int32_t off)
{
    uint32_t lo = 0, hi = l->count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        int32_t mo = (int32_t)l->v[mid].off;
        if (mo == off) return (int)mid;
        if (mo < off) lo = mid + 1; else hi = mid;
    }
    return -1;
}
