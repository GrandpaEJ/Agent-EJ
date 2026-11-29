#include "elf.h"

#include <limits.h>
#include <string.h>

static int cache_strings(elf_ctx *c, uint32_t idx, const char **out, size_t *out_size)
{
    if (idx >= c->shnum)
        return 0;
    const elf_section *s = elf_section_at(c, (int)idx);
    if (!s || s->sh_type != ELF_SHT_STRTAB ||
        !elf__range(c->size, s->offset, s->size))
        return 0;
    *out = (const char *)(c->data + s->offset);
    *out_size = (size_t)s->size;
    return 1;
}

static int cache_symbols(elf_ctx *c, uint32_t idx, int dyn)
{
    const elf_section *s = elf_section_at(c, (int)idx);
    uint32_t expect = c->is64 ? 24u : 16u;
    uint64_t es = s && s->entsize ? s->entsize : expect;

    if (!s || s->sh_type != (uint32_t)(dyn ? ELF_SHT_DYNSYM : ELF_SHT_SYMTAB) ||
        es < expect || es > UINT32_MAX || !elf__range(c->size, s->offset, s->size))
        return 0;
    uint64_t num = s->size / es;
    if (num == 0)
        return 0;
    if (num > (uint64_t)INT_MAX / 2)
        num = (uint64_t)INT_MAX / 2;

    uint64_t *off = dyn ? &c->dynsym_off : &c->symtab_off;
    uint32_t *ent = dyn ? &c->dynsym_entsize : &c->symtab_entsize;
    uint32_t *cnt = dyn ? &c->dynsym_num : &c->symtab_num;
    int *slot = dyn ? &c->dynsym_idx : &c->symtab_idx;
    *slot = (int)idx;
    *off = s->offset;
    *ent = (uint32_t)es;
    *cnt = (uint32_t)num;
    return 1;
}
static void cache_dynamic(elf_ctx *c, uint32_t idx)
{
    const elf_section *s = elf_section_at(c, (int)idx);
    uint32_t expect = c->is64 ? 16u : 8u;
    uint64_t es = s && s->entsize ? s->entsize : expect;

    if (!s || s->sh_type != ELF_SHT_DYNAMIC || es < expect || es > UINT32_MAX ||
        !elf__range(c->size, s->offset, s->size))
        return;
    uint64_t num = s->size / es;
    if (num > (uint64_t)INT_MAX / 2)
        num = (uint64_t)INT_MAX / 2;
    c->dynamic_idx = (int)idx;
    c->dynamic_off = s->offset;
    c->dynamic_entsize = (uint32_t)es;
    c->dynamic_num = (uint32_t)num;
}
static int find_idx(const elf_ctx *c, const char *name)
{
    for (uint32_t i = 0; i < c->shnum; i++) {
        const elf_section *s = elf_section_at(c, (int)i);
        if (s && strcmp(s->name, name) == 0)
            return (int)i;
    }
    return -1;
}

void elf__cache_tables(elf_ctx *c)
{
    int dynsym = -1, symtab = -1, dynamic = -1;
    uint32_t dynsym_link = 0, symtab_link = 0, dynamic_link = 0;

    for (uint32_t i = 0; i < c->shnum; i++) {
        const elf_section *s = elf_section_at(c, (int)i);
        if (!s)
            break;
        if (s->sh_type == ELF_SHT_DYNSYM && dynsym < 0) {
            dynsym = (int)i; dynsym_link = s->link;
        } else if (s->sh_type == ELF_SHT_SYMTAB && symtab < 0) {
            symtab = (int)i; symtab_link = s->link;
        } else if (s->sh_type == ELF_SHT_DYNAMIC && dynamic < 0) {
            dynamic = (int)i; dynamic_link = s->link;
        }
    }

    if (dynsym >= 0 && !cache_symbols(c, (uint32_t)dynsym, 1))
        dynsym = -1;
    if (symtab >= 0 && !cache_symbols(c, (uint32_t)symtab, 0))
        symtab = -1;

    if (dynsym >= 0)
        cache_strings(c, dynsym_link, &c->dynstr, &c->dynstr_size);
    if (!c->dynstr) {
        int i = find_idx(c, ".dynstr");
        if (i >= 0)
            cache_strings(c, (uint32_t)i, &c->dynstr, &c->dynstr_size);
    }
    if (dynamic >= 0) {
        cache_dynamic(c, (uint32_t)dynamic);
        if (!c->dynstr)
            cache_strings(c, dynamic_link, &c->dynstr, &c->dynstr_size);
    }
    if (symtab >= 0)
        cache_strings(c, symtab_link, &c->strtab, &c->strtab_size);
    if (!c->strtab) {
        int i = find_idx(c, ".strtab");
        if (i >= 0)
            cache_strings(c, (uint32_t)i, &c->strtab, &c->strtab_size);
    }
}

static const elf_symbol *fill_symbol(const elf_ctx *c, uint64_t off,
                                     const char *strtab, size_t strtab_size)
{
    elf_ctx *m = (elf_ctx *)c;
    elf_symbol *s = &m->sym_scratch;
    const uint8_t *p = c->data + off;
    uint8_t info = c->is64 ? p[4] : p[12];
    uint8_t other = c->is64 ? p[5] : p[13];
    uint32_t nameoff = elf__rd32(p, c->big_endian);

    memset(s, 0, sizeof(*s));
    s->bind = (uint8_t)(info >> 4);
    s->type = (uint8_t)(info & 0x0f);
    s->visibility = (uint8_t)(other & 0x03);
    s->shndx = c->is64 ? p[6] : p[14];
    if (c->is64) {
        s->value = elf__rd64(p + 8, c->big_endian);
        s->size = elf__rd64(p + 16, c->big_endian);
    } else {
        s->value = elf__rd32(p + 4, c->big_endian); s->size = elf__rd32(p + 8, c->big_endian);
    }
    s->name = elf__string_in(strtab, strtab_size, nameoff);
    if (!s->name)
        s->name = "";
    return s;
}

int elf_symbol_count(const elf_ctx *c)
{
    int n = 0;
    if (!c)
        return 0;
    if (c->dynsym_idx >= 0 && c->dynsym_num > 1)
        n += (int)c->dynsym_num - 1;
    if (c->symtab_idx >= 0 && c->symtab_num > 1)
        n += (int)c->symtab_num - 1;
    return n;
}

const elf_symbol *elf_symbol_at(const elf_ctx *c, int i)
{
    if (!c || i < 0)
        return NULL;
    if (c->dynsym_idx >= 0 && c->dynsym_num > 1) {
        int n = (int)c->dynsym_num - 1;
        if (i < n)
            return fill_symbol(c, c->dynsym_off + (uint64_t)(i + 1) * c->dynsym_entsize,
                               c->dynstr, c->dynstr_size);
        i -= n;
    }
    if (c->symtab_idx >= 0 && c->symtab_num > 1 &&
        (uint32_t)i < c->symtab_num - 1)
        return fill_symbol(c, c->symtab_off + (uint64_t)(i + 1) * c->symtab_entsize,
                           c->strtab, c->strtab_size);
    return NULL;
}

const elf_symbol *elf_find_symbol(const elf_ctx *c, const char *name)
{
    if (!c || !name)
        return NULL;
    int n = elf_symbol_count(c);
    for (int i = 0; i < n; i++) {
        const elf_symbol *s = elf_symbol_at(c, i);
        if (s && strcmp(s->name, name) == 0)
            return s;
    }
    return NULL;
}

const char *elf_symbol_name(const elf_ctx *c, int i)
{ const elf_symbol *s = elf_symbol_at(c, i); return s ? s->name : ""; }
uint32_t elf__dynamic_count(const elf_ctx *c) { return c ? c->dynamic_num : 0; }

int elf__dynamic_get(const elf_ctx *c, uint32_t i, uint64_t *tag, uint64_t *val)
{
    if (!c || i >= c->dynamic_num)
        return 0;
    const uint8_t *p = c->data + c->dynamic_off +
                       (uint64_t)i * c->dynamic_entsize;
    if (c->is64) {
        *tag = elf__rd64(p, c->big_endian); *val = elf__rd64(p + 8, c->big_endian);
    } else {
        *tag = elf__rd32(p, c->big_endian); *val = elf__rd32(p + 4, c->big_endian);
    }
    return 1;
}

/* Find the nth (n < 0: any) dynamic tag before DT_NULL. */
static int dyn_find(const elf_ctx *c, uint64_t want, int n, uint64_t *val)
{
    int seen = 0;
    for (uint32_t i = 0; i < c->dynamic_num; i++) {
        uint64_t tag, v;
        if (!elf__dynamic_get(c, i, &tag, &v) || tag == ELF_DT_NULL)
            break;
        if (tag == want && (n < 0 || seen++ == n)) {
            *val = v;
            return 1;
        }
    }
    return 0;
}

int elf_needed_count(const elf_ctx *c)
{
    int n = 0;
    if (!c || c->dynamic_idx < 0 || !c->dynstr)
        return 0;
    for (uint32_t i = 0; i < c->dynamic_num; i++) {
        uint64_t tag, val;
        if (!elf__dynamic_get(c, i, &tag, &val) || tag == ELF_DT_NULL)
            break;
        if (tag == ELF_DT_NEEDED)
            n++;
    }
    return n;
}

const char *elf_needed(const elf_ctx *c, int i)
{
    uint64_t val;
    if (!c || c->dynamic_idx < 0 || !c->dynstr || i < 0 ||
        !dyn_find(c, ELF_DT_NEEDED, i, &val))
        return NULL;
    return elf__string_in(c->dynstr, c->dynstr_size, val);
}

const char *elf_soname(const elf_ctx *c)
{
    uint64_t val;
    if (!c || c->dynamic_idx < 0 || !c->dynstr ||
        !dyn_find(c, ELF_DT_SONAME, -1, &val))
        return NULL;
    return elf__string_in(c->dynstr, c->dynstr_size, val);
}
