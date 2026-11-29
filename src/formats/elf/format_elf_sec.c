#include "elf.h"

#include <limits.h>
#include <string.h>

const char *elf__string_in(const char *tab, size_t tab_size, uint64_t off)
{
    if (!tab || off >= (uint64_t)tab_size)
        return NULL;
    const char *s = tab + (size_t)off;
    if (!memchr(s, '\0', tab_size - (size_t)off))
        return NULL;               /* unterminated entry: refuse to expose it */
    return s;
}

int elf_section_count(const elf_ctx *c)
{
    return c ? (int)c->shnum : 0;
}

const elf_section *elf_section_at(const elf_ctx *c, int i)
{
    if (!c || i < 0 || (uint32_t)i >= c->shnum)
        return NULL;

    elf_ctx *m = (elf_ctx *)c;     /* scratch slot; context was allocated mutable */
    elf_section *s = &m->sec_scratch;
    const uint8_t *p = c->data + c->shoff + (uint64_t)i * c->shentsize;
    uint32_t nameoff = elf__rd32(p, c->big_endian);

    memset(s, 0, sizeof(*s));
    s->name = "";
    if (c->shstr) {
        const char *name = elf__string_in(c->shstr, c->shstr_size, nameoff);
        if (name)
            s->name = name;
    }
    s->sh_type = elf__rd32(p + 4, c->big_endian);
    if (c->is64) {
        s->flags = elf__rd64(p + 8, c->big_endian);
        s->addr = elf__rd64(p + 16, c->big_endian);
        s->offset = elf__rd64(p + 24, c->big_endian);
        s->size = elf__rd64(p + 32, c->big_endian);
        s->link = elf__rd32(p + 40, c->big_endian);
        s->info = elf__rd32(p + 44, c->big_endian);
        s->addralign = elf__rd32(p + 48, c->big_endian);
        s->entsize = elf__rd64(p + 56, c->big_endian);
    } else {
        s->flags = elf__rd32(p + 8, c->big_endian);
        s->addr = elf__rd32(p + 12, c->big_endian);
        s->offset = elf__rd32(p + 16, c->big_endian);
        s->size = elf__rd32(p + 20, c->big_endian);
        s->link = elf__rd32(p + 24, c->big_endian);
        s->info = elf__rd32(p + 28, c->big_endian);
        s->addralign = elf__rd32(p + 32, c->big_endian);
        s->entsize = elf__rd32(p + 36, c->big_endian);
    }
    return s;
}

const elf_section *elf_find_section(const elf_ctx *c, const char *name)
{
    if (!c || !name)
        return NULL;
    for (uint32_t i = 0; i < c->shnum; i++) {
        const elf_section *s = elf_section_at(c, (int)i);
        if (s && strcmp(s->name, name) == 0)
            return s;
    }
    return NULL;
}

int elf_segment_count(const elf_ctx *c)
{
    return c ? (int)c->phnum : 0;
}

const elf_segment *elf_segment_at(const elf_ctx *c, int i)
{
    if (!c || i < 0 || (uint32_t)i >= c->phnum)
        return NULL;

    elf_ctx *m = (elf_ctx *)c;
    elf_segment *s = &m->seg_scratch;
    const uint8_t *p = c->data + c->phoff + (uint64_t)i * c->phentsize;

    memset(s, 0, sizeof(*s));
    if (c->is64) {
        s->type = elf__rd32(p, c->big_endian);
        s->flags = elf__rd32(p + 4, c->big_endian);
        s->offset = elf__rd64(p + 8, c->big_endian);
        s->vaddr = elf__rd64(p + 16, c->big_endian);
        s->filesz = elf__rd64(p + 32, c->big_endian);
        s->memsz = elf__rd64(p + 40, c->big_endian);
        s->align = elf__rd64(p + 48, c->big_endian);
    } else {
        s->type = elf__rd32(p, c->big_endian);
        s->offset = elf__rd32(p + 4, c->big_endian);
        s->vaddr = elf__rd32(p + 8, c->big_endian);
        s->filesz = elf__rd32(p + 16, c->big_endian);
        s->memsz = elf__rd32(p + 20, c->big_endian);
        s->flags = elf__rd32(p + 24, c->big_endian);
        s->align = elf__rd32(p + 28, c->big_endian);
    }
    return s;
}

int elf__load_sections(elf_ctx *c)
{
    c->shstr = NULL;
    c->shstr_size = 0;
    if (c->shoff == 0) {           /* no section header table at all */
        c->shnum = 0;
        return 1;
    }

    uint32_t expect = c->is64 ? 64u : 40u;
    if (c->shentsize < expect || !elf__range(c->size, c->shoff, expect))
        return 0;

    const uint8_t *s0 = c->data + c->shoff;
    uint64_t n = c->shnum;
    if (n == 0)                    /* e_shnum escape: real count in sh_size[0] */
        n = c->is64 ? elf__rd64(s0 + 32, c->big_endian)
                    : elf__rd32(s0 + 20, c->big_endian);
    if (n > (uint64_t)INT_MAX)
        return 0;
    if (n != 0 && !elf__range(c->size, c->shoff, n * c->shentsize))
        return 0;

    uint32_t stridx = c->shstrndx;
    if (stridx == ELF_SHN_XINDEX)  /* SHN_XINDEX: real index in sh_link[0] */
        stridx = n == 0 ? 0 : (c->is64 ? elf__rd32(s0 + 40, c->big_endian)
                                       : elf__rd32(s0 + 24, c->big_endian));
    if (stridx >= (uint32_t)n)
        stridx = 0;                /* broken shstrndx: names become "" */

    c->shnum = (uint32_t)n;
    c->shstrndx = stridx;
    if (n == 0 || stridx == 0)
        return 1;

    const uint8_t *sh = c->data + c->shoff + (uint64_t)stridx * c->shentsize;
    uint32_t type = elf__rd32(sh + 4, c->big_endian);
    uint64_t off = c->is64 ? elf__rd64(sh + 24, c->big_endian)
                           : elf__rd32(sh + 16, c->big_endian);
    uint64_t sz = c->is64 ? elf__rd64(sh + 32, c->big_endian)
                          : elf__rd32(sh + 20, c->big_endian);
    if (type == ELF_SHT_STRTAB && elf__range(c->size, off, sz)) {
        c->shstr = (const char *)(c->data + off);
        c->shstr_size = (size_t)sz;
    }
    return 1;
}

int elf__load_segments(elf_ctx *c)
{
    if (c->phoff == 0 || c->phnum == 0) {
        c->phnum = 0;
        return 1;
    }

    uint32_t expect = c->is64 ? 56u : 32u;
    if (c->phentsize < expect)
        return 0;

    uint64_t n = c->phnum;
    if (n == 0xffff) {             /* PN_XNUM: real count in sh_info[0] */
        if (c->shnum == 0 || !elf__range(c->size, c->shoff, c->shentsize))
            return 0;
        const uint8_t *s0 = c->data + c->shoff;
        n = c->is64 ? elf__rd32(s0 + 44, c->big_endian)
                    : elf__rd32(s0 + 28, c->big_endian);
    }
    if (n > (uint64_t)INT_MAX)
        return 0;
    if (n != 0 && !elf__range(c->size, c->phoff, n * c->phentsize))
        return 0;

    c->phnum = (uint32_t)n;
    return 1;
}
