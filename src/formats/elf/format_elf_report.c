#include "elf.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fortify_name(const char *name)
{
    size_t n = strlen(name);
    return n >= 6 && name[0] == '_' && name[1] == '_' &&
           memcmp(name + n - 4, "_chk", 4) == 0;
}

int elf_security_flags(const elf_ctx *c)
{
    if (!c)
        return 0;

    int flags = 0, have_stack = 0, nx_stack = 0;
    int interp = 0, relro = 0, pie_flag = 0, bind_now = 0, rpath = 0;

    int segs = elf_segment_count(c);
    for (int i = 0; i < segs; i++) {
        const elf_segment *s = elf_segment_at(c, i);
        if (!s)
            break;
        if (s->type == ELF_PT_GNU_STACK) {
            have_stack = 1;
            if (!(s->flags & ELF_PF_X))
                nx_stack = 1;
        }
        if (s->type == ELF_PT_GNU_RELRO)
            relro = 1;
        if (s->type == ELF_PT_INTERP)
            interp = 1;
    }

    uint32_t dyn_n = elf__dynamic_count(c);
    for (uint32_t i = 0; i < dyn_n; i++) {
        uint64_t tag, val;
        if (!elf__dynamic_get(c, i, &tag, &val) || tag == ELF_DT_NULL)
            break;
        if (tag == ELF_DT_BIND_NOW)
            bind_now = 1;
        else if (tag == ELF_DT_FLAGS && (val & ELF_DF_BIND_NOW))
            bind_now = 1;
        else if (tag == ELF_DT_FLAGS_1) {
            if (val & ELF_DF_1_NOW)
                bind_now = 1;
            if (val & ELF_DF_1_PIE)
                pie_flag = 1;
        } else if (tag == ELF_DT_RPATH || tag == ELF_DT_RUNPATH)
            rpath = 1;
    }

    if (have_stack && nx_stack)
        flags |= 1;
    if (c->type == ELF_ET_DYN && (interp || pie_flag))
        flags |= 2;
    if (relro)
        flags |= 4;
    if (bind_now)
        flags |= 8;

    int syms = elf_symbol_count(c);
    for (int i = 0; i < syms; i++) {
        const elf_symbol *s = elf_symbol_at(c, i);
        if (!s)
            continue;
        if (strcmp(s->name, "__stack_chk_fail") == 0)
            flags |= 16;
        if (fortify_name(s->name))
            flags |= 32;
    }
    if (rpath)
        flags |= 64;
    return flags;
}

char *elf_security_text(const elf_ctx *c)
{
    if (!c)
        return NULL;
    static const struct {
        unsigned bit;
        const char *name;
    } names[] = {
        { 1, "NX" }, { 2, "PIE" }, { 4, "RELRO" }, { 8, "BIND_NOW" },
        { 16, "CANARY" }, { 32, "FORTIFY" }, { 64, "RPATH" }
    };
    int flags = elf_security_flags(c);
    size_t cap = 1;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (flags & (int)names[i].bit)
            cap += strlen(names[i].name) + 1;

    char *out = malloc(cap);
    if (!out)
        return NULL;
    size_t len = 0;
    out[0] = '\0';
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (!(flags & (int)names[i].bit))
            continue;
        if (len)
            out[len++] = ' ';
        size_t n = strlen(names[i].name);
        memcpy(out + len, names[i].name, n);
        len += n;
        out[len] = '\0';
    }
    return out;
}

struct rbuf {
    char  *p;
    size_t len;
    size_t cap;
};

static int rb_add(struct rbuf *b, const char *fmt, ...)
{
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int need = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (need < 0) {
        va_end(ap);
        return 0;
    }

    size_t want = b->len + (size_t)need + 1;
    if (want > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < want) {
            if (cap > ((size_t)-1) / 2) {
                va_end(ap);
                return 0;
            }
            cap *= 2;
        }
        char *np = realloc(b->p, cap);
        if (!np) {
            va_end(ap);
            return 0;
        }
        b->p = np;
        b->cap = cap;
    }
    vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap);
    va_end(ap);
    b->len += (size_t)need;
    return 1;
}

char *elf_report(const elf_ctx *c)
{
    if (!c)
        return NULL;

    struct rbuf b = { NULL, 0, 0 };
    uint32_t needed = (uint32_t)elf_needed_count(c);
    uint32_t show = needed > 256 ? 256 : needed;

#define ADD(...) do { if (!rb_add(&b, __VA_ARGS__)) goto fail; } while (0)

    ADD("%s %s-endian %s %s\n", c->is64 ? "ELF64" : "ELF32",
        c->big_endian ? "big" : "little", elf_type_name(c),
        elf_machine_name(c));
    ADD("entry\t0x%llx\n", (unsigned long long)elf_entry(c));
    ADD("sections\t%d\n", elf_section_count(c));
    ADD("segments\t%d\n", elf_segment_count(c));
    ADD("symbols\t%d\n", elf_symbol_count(c));
    ADD("needed\t%u\n", needed);
    for (uint32_t i = 0; i < show; i++) {
        const char *lib = elf_needed(c, (int)i);
        ADD("lib\t%s\n", lib ? lib : "");
    }
    if (needed > show)
        ADD("libs-truncated\t%u\n", needed - show);

    const char *soname = elf_soname(c);
    if (soname)
        ADD("soname\t%s\n", soname);

    char *sec = elf_security_text(c);
    if (!rb_add(&b, "security\t%s\n", sec ? sec : "")) {
        free(sec);
        goto fail;
    }
    free(sec);
#undef ADD
    return b.p;

fail:
    free(b.p);
    return NULL;
}
