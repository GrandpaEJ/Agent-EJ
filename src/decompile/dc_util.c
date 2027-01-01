#include "dc_internal.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int dcsb_add(dcsb *b, const char *fmt, ...)
{
    char stack[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(stack, sizeof(stack), fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if (b->len + (size_t)n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 1024;
        while (cap < b->len + (size_t)n + 1) cap *= 2;
        char *p = realloc(b->buf, cap);
        if (!p) return -1;
        b->buf = p;
        b->cap = cap;
    }
    if ((size_t)n < sizeof(stack)) {
        memcpy(b->buf + b->len, stack, (size_t)n);
        b->len += (size_t)n;
    } else {
        va_list ap2;
        va_start(ap2, fmt);
        vsnprintf(b->buf + b->len, b->cap - b->len, fmt, ap2);
        va_end(ap2);
        b->len += (size_t)n;
    }
    b->buf[b->len] = '\0';
    return 0;
}

void dcsb_free(dcsb *b)
{
    free(b->buf);
    b->buf = NULL;
    b->len = b->cap = 0;
}

int dcpool_get(dcpool *p, const char *s)
{
    if (!s || !s[0]) return 0;
    for (int i = 0; i < p->n; i++)
        if (strcmp(p->v[i], s) == 0) return i + 1;
    if (p->n >= p->cap) {
        int cap = p->cap ? p->cap * 2 : 16;
        char **v = realloc(p->v, (size_t)cap * sizeof(char *));
        if (!v) return 0;
        p->v = v;
        p->cap = cap;
    }
    p->v[p->n] = strdup(s);
    if (!p->v[p->n]) return 0;
    p->n++;
    return p->n;
}

const char *dcpool_str(dcpool *p, int id)
{
    if (id <= 0 || id > p->n) return NULL;
    return p->v[id - 1];
}

void dcpool_free(dcpool *p)
{
    for (int i = 0; i < p->n; i++) free(p->v[i]);
    free(p->v);
    p->v = NULL;
    p->n = p->cap = 0;
}

static const char *KEYWORDS[] = {
    "abstract", "assert", "boolean", "break", "byte", "case", "catch", "char",
    "class", "const", "continue", "default", "do", "double", "else", "enum",
    "extends", "final", "finally", "float", "for", "goto", "if", "implements",
    "import", "instanceof", "int", "interface", "long", "native", "new",
    "package", "private", "protected", "public", "return", "short", "static",
    "strictfp", "super", "switch", "synchronized", "this", "throw", "throws",
    "transient", "try", "void", "volatile", "while", "true", "false", "null",
    NULL
};

static int is_kw(const char *s)
{
    for (int i = 0; KEYWORDS[i]; i++)
        if (strcmp(KEYWORDS[i], s) == 0) return 1;
    return 0;
}

const char *dc_ident(const char *name, char *buf, size_t cap)
{
    if (!name) name = "";
    size_t n = strlen(name);
    if (n >= cap) n = cap - 1;
    memcpy(buf, name, n);
    buf[n] = '\0';
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)buf[i];
        int ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                 ch == '_' || ch == '$' || (i > 0 && ch >= '0' && ch <= '9');
        if (!ok) buf[i] = '_';
    }
    if (n == 0 || is_kw(buf)) {
        size_t l = strlen(buf);
        if (l + 2 < cap) {
            memmove(buf + 1, buf, l + 1);
            buf[0] = '_';
        }
    }
    return buf;
}

const char *dc_jname(const char *internal, char *buf, size_t cap)
{
    if (!internal) { buf[0] = '\0'; return buf; }
    const char *src = internal;
    if (strncmp(src, "java/lang/", 10) == 0 && strchr(src + 10, '/') == NULL)
        src += 10;
    size_t j = 0;
    char seg[256];
    size_t sl = 0;
    for (size_t i = 0; ; i++) {
        char ch = src[i];
        if (ch == '/' || ch == '\0') {
            seg[sl] = '\0';
            char id[256];
            dc_ident(seg, id, sizeof(id));
            size_t l = strlen(id);
            if (j + l + 2 < cap) {
                memcpy(buf + j, id, l);
                j += l;
                if (ch == '/') buf[j++] = '.';
            }
            sl = 0;
            if (ch == '\0') break;
            continue;
        }
        if (sl + 1 < sizeof(seg)) seg[sl++] = ch;
    }
    buf[j] = '\0';
    return buf;
}

const char *dc_jtype_of_class(const char *internal, char *buf, size_t cap)
{
    return dc_jname(internal, buf, cap);
}

const char *dc_jtype(const char *desc, char *buf, size_t cap)
{
    if (!desc || !desc[0]) { snprintf(buf, cap, "Object"); return buf; }
    if (desc[0] == 'L') {
        size_t n = strlen(desc);
        if (n >= 3 && desc[n - 1] == ';') {
            char tmp[512];
            size_t m = n - 2;
            if (m >= sizeof(tmp)) m = sizeof(tmp) - 1;
            memcpy(tmp, desc + 1, m);
            tmp[m] = '\0';
            dc_jname(tmp, buf, cap);
            return buf;
        }
    }
    if (desc[0] == '[') {
        char inner[512];
        dc_jtype(desc + 1, inner, sizeof(inner));
        snprintf(buf, cap, "%s[]", inner);
        return buf;
    }
    const char *t = NULL;
    switch (desc[0]) {
    case 'V': t = "void"; break;
    case 'Z': t = "boolean"; break;
    case 'B': t = "byte"; break;
    case 'S': t = "short"; break;
    case 'C': t = "char"; break;
    case 'I': t = "int"; break;
    case 'J': t = "long"; break;
    case 'F': t = "float"; break;
    case 'D': t = "double"; break;
    default: t = NULL; break;
    }
    if (t) snprintf(buf, cap, "%s", t);
    else snprintf(buf, cap, "%s", desc);
    return buf;
}

void dc_escape(dcsb *b, const char *s)
{
    dcsb_add(b, "\"");
    if (!s) s = "";
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char ch = *p;
        if (ch == '"' || ch == '\\') dcsb_add(b, "\\%c", ch);
        else if (ch == '\n') dcsb_add(b, "\\n");
        else if (ch == '\r') dcsb_add(b, "\\r");
        else if (ch == '\t') dcsb_add(b, "\\t");
        else if (ch == '\b') dcsb_add(b, "\\b");
        else if (ch == '\f') dcsb_add(b, "\\f");
        else if (ch < 0x20 || ch == 0x7f) dcsb_add(b, "\\%03o", ch);
        else if (ch < 0x80) dcsb_add(b, "%c", ch);
        else dcsb_add(b, "%c", ch);
    }
    dcsb_add(b, "\"");
}

char dc_kind_suffix(int cfkind)
{
    switch (cfkind) {
    case CF_T_FLOAT: return 'f';
    case CF_T_LONG: return 'j';
    case CF_T_DOUBLE: return 'd';
    case CF_T_OBJ: case CF_T_NULL: return 'o';
    default: return 'i';
    }
}

const char *dc_vref(dcm *x, uint32_t reg, int cfkind, char *buf, size_t cap)
{
    char suf = dc_kind_suffix(cfkind);
    int bit = suf == 'i' ? DC_U_I : suf == 'j' ? DC_U_J : suf == 'f' ? DC_U_F :
              suf == 'd' ? DC_U_D : DC_U_O;
    if (reg < x->regs) x->used[reg] |= (uint8_t)bit;
    snprintf(buf, cap, "r%u%c", reg, suf);
    return buf;
}
