#include "cf_internal.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* Decode a smali string literal token ("...") into UTF-8. */
char *cf_unquote_smali(const char *raw)
{
    if (!raw) return strdup("");
    size_t n = strlen(raw), j = 0;
    char *out = malloc(n + 1);
    if (!out) return NULL;
    size_t i = 0;
    if (n >= 2 && raw[0] == '"') { i = 1; n = strlen(raw) - (raw[n - 1] == '"' ? 1 : 0); }
    while (i < n) {
        char c = raw[i++];
        if (c != '\\' || i >= n) { out[j++] = c; continue; }
        char e = raw[i++];
        switch (e) {
        case 'n': out[j++] = '\n'; break;
        case 't': out[j++] = '\t'; break;
        case 'r': out[j++] = '\r'; break;
        case 'b': out[j++] = '\b'; break;
        case 'f': out[j++] = '\f'; break;
        case '0': out[j++] = '\0'; break;
        default: out[j++] = e; break;
        }
    }
    out[j] = '\0';
    return out;
}

uint32_t cf_reg(uint32_t raw, uint32_t regs, uint32_t ins_count)
{
    if (raw & 0x80000000u) return regs - ins_count + (raw & 0x7FFFFFFFu);
    return raw;
}

int cf_desc_kind(const char *d, int *wide, const char **next)
{
    if (wide) *wide = 0;
    if (!d || !*d) return CF_T_UNK;
    const char *p = d;
    switch (*p) {
    case 'Z': case 'B': case 'C': case 'S': case 'I':
        if (next) *next = p + 1;
        return CF_T_INT;
    case 'F':
        if (next) *next = p + 1;
        return CF_T_FLOAT;
    case 'J':
        if (wide) *wide = 1;
        if (next) *next = p + 1;
        return CF_T_LONG;
    case 'D':
        if (wide) *wide = 1;
        if (next) *next = p + 1;
        return CF_T_DOUBLE;
    case 'V':
        if (next) *next = p + 1;
        return CF_T_UNK;
    case 'L':
        while (*p && *p != ';') p++;
        if (*p) p++;
        if (next) *next = p;
        return CF_T_OBJ;
    case '[':
        while (*p == '[') p++;
        if (*p == 'L') {
            while (*p && *p != ';') p++;
            if (*p) p++;
        } else if (*p) {
            p++;
        }
        if (next) *next = p;
        return CF_T_OBJ;
    default:
        if (next) *next = p + 1;
        return CF_T_UNK;
    }
}

int cf_sig_ret_kind(const char *sig, int *wide)
{
    if (wide) *wide = 0;
    if (!sig) return CF_T_UNK;
    const char *p = strchr(sig, ')');
    if (!p || !p[1]) return CF_T_UNK;
    return cf_desc_kind(p + 1, wide, NULL);
}

int cf_desc_arg_kind(const char *sig, uint32_t index, int *out_wide)
{
    if (out_wide) *out_wide = 0;
    if (!sig) return -1;
    const char *p = strchr(sig, '(');
    if (!p) return -1;
    p++;
    uint32_t i = 0;
    while (*p && *p != ')') {
        int wide = 0;
        const char *next = NULL;
        int k = cf_desc_kind(p, &wide, &next);
        if (i == index) {
            if (out_wide) *out_wide = wide;
            return k;
        }
        if (!next || next == p) break;
        p = next;
        i++;
    }
    return -1;
}

int cf_parse_field_ref(const char *ref, char *cls, size_t csz,
                       char *name, size_t nsz, char *desc, size_t dsz)
{
    if (!ref) return -1;
    const char *arrow = strstr(ref, "->");
    if (!arrow) return -1;
    const char *c = ref;
    size_t cl = (size_t)(arrow - ref);
    if (cl >= 2 && ref[0] == 'L' && ref[cl - 1] == ';') { c = ref + 1; cl -= 2; }
    if (cl >= csz) cl = csz - 1;
    memcpy(cls, c, cl);
    cls[cl] = '\0';
    const char *n = arrow + 2;
    const char *colon = strchr(n, ':');
    if (!colon) return -1;
    size_t nl = (size_t)(colon - n);
    if (nl >= nsz) nl = nsz - 1;
    memcpy(name, n, nl);
    name[nl] = '\0';
    snprintf(desc, dsz, "%s", colon + 1);
    return 0;
}

int cf_parse_method_ref(const char *ref, char *cls, size_t csz,
                        char *name, size_t nsz, char *desc, size_t dsz)
{
    if (!ref) return -1;
    const char *arrow = strstr(ref, "->");
    if (!arrow) return -1;
    const char *c = ref;
    size_t cl = (size_t)(arrow - ref);
    if (cl >= 2 && ref[0] == 'L' && ref[cl - 1] == ';') { c = ref + 1; cl -= 2; }
    if (cl >= csz) cl = csz - 1;
    memcpy(cls, c, cl);
    cls[cl] = '\0';
    const char *n = arrow + 2;
    const char *paren = strchr(n, '(');
    if (!paren) return -1;
    size_t nl = (size_t)(paren - n);
    if (nl >= nsz) nl = nsz - 1;
    memcpy(name, n, nl);
    name[nl] = '\0';
    snprintf(desc, dsz, "%s", paren);
    return 0;
}

int cf_unop_src_kind(uint8_t op)
{
    switch (op) {
    case 0x7b: case 0x7c: case 0x81: case 0x82: case 0x83:
    case 0x8d: case 0x8e: case 0x8f: return CF_T_INT;
    case 0x7d: case 0x7e: case 0x84: case 0x85: case 0x86: return CF_T_LONG;
    case 0x7f: case 0x87: case 0x88: case 0x89: return CF_T_FLOAT;
    case 0x80: case 0x8a: case 0x8b: case 0x8c: return CF_T_DOUBLE;
    default: return -1;
    }
}

int cf_unop_dst_kind(uint8_t op)
{
    switch (op) {
    case 0x7b: case 0x7c: case 0x84: case 0x87: case 0x8a:
    case 0x8d: case 0x8e: case 0x8f: return CF_T_INT;
    case 0x7d: case 0x7e: case 0x81: case 0x88: case 0x8b: return CF_T_LONG;
    case 0x7f: case 0x82: case 0x85: case 0x8c: return CF_T_FLOAT;
    case 0x80: case 0x83: case 0x86: case 0x89: return CF_T_DOUBLE;
    default: return -1;
    }
}

int cf_binop_kind(uint8_t op)
{
    if (op >= 0xb0 && op <= 0xba) op = (uint8_t)(0x90 + (op - 0xb0));
    else if (op >= 0xbb && op <= 0xc5) op = (uint8_t)(0x9b + (op - 0xbb));
    else if (op >= 0xc6 && op <= 0xca) op = (uint8_t)(0xa6 + (op - 0xc6));
    else if (op >= 0xcb && op <= 0xcf) op = (uint8_t)(0xab + (op - 0xcb));
    if (op >= 0x90 && op <= 0x9a) return CF_T_INT;
    if (op >= 0x9b && op <= 0xa5) return CF_T_LONG;
    if (op >= 0xa6 && op <= 0xaa) return CF_T_FLOAT;
    if (op >= 0xab && op <= 0xaf) return CF_T_DOUBLE;
    return -1;
}

uint32_t cf_invoke_reg_count(const smali_insn_t *ins)
{
    if (!ins) return 0;
    if (ins->fmt == 14 || ins->fmt == 15) return ins->vA;
    return 0;
}

int cf_invoke_reg_at(const smali_insn_t *ins, uint32_t idx, uint32_t regs,
                     uint32_t ins_count, uint32_t *out)
{
    uint32_t raw;
    if (ins->fmt == 14) {
        if (idx >= 5 || idx >= ins->vA) return -1;
        raw = ins->regs[idx];
    } else if (ins->fmt == 15) {
        if (idx >= ins->vA) return -1;
        raw = ins->vC + idx;
    } else {
        return -1;
    }
    *out = cf_reg(raw, regs, ins_count);
    return 0;
}
