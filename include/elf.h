#ifndef AGENT_EJ_ELF_H
#define AGENT_EJ_ELF_H

/*
 * Zero-copy ELF reader.
 *
 * The parser maps no memory and copies no file bytes: every name/symbol string
 * points into the buffer given to elf_parse(), which must outlive the context.
 * Section/symbol/segment accessors return a decoded view stored in the context
 * (scratch slot).  That pointer stays valid until the next accessor call on the
 * same context -- copy the struct if it must be retained.  Contexts are not
 * thread-safe, but independent contexts share no mutable state.
 */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;          /* points into input bytes; valid while data is alive; "" if none */
    uint32_t    sh_type;
    uint64_t    flags, addr, offset, size, entsize;
    uint32_t    link, info, addralign;
} elf_section;

typedef struct {
    const char *name;          /* points into input bytes; valid while data is alive; "" if none */
    uint64_t    value, size;
    uint8_t     bind, type, visibility, shndx;
} elf_symbol;

typedef struct {
    uint64_t    offset, vaddr, filesz, memsz, align;
    uint32_t    type, flags;
} elf_segment;

typedef struct elf_ctx elf_ctx;

elf_ctx *elf_parse(const uint8_t *data, size_t size);  /* NULL if not a valid ELF */
void     elf_free(elf_ctx *ctx);                        /* never frees `data` */

int      elf_class(const elf_ctx *c);      /* 32 or 64, 0 invalid */
int      elf_endian(const elf_ctx *c);     /* 0 little, 1 big */
int      elf_type(const elf_ctx *c);       /* ET_* value */
int      elf_machine(const elf_ctx *c);    /* EM_* value */
const char *elf_type_name(const elf_ctx *c);     /* static string */
const char *elf_machine_name(const elf_ctx *c);  /* static string, "unknown" fallback */
uint64_t elf_entry(const elf_ctx *c);

int      elf_section_count(const elf_ctx *c);
const elf_section *elf_section_at(const elf_ctx *c, int i);
const elf_section *elf_find_section(const elf_ctx *c, const char *name);

int      elf_segment_count(const elf_ctx *c);
const elf_segment *elf_segment_at(const elf_ctx *c, int i);

/* Symbols: dynsym entries first, then .symtab entries (skips index 0 of each). */
int      elf_symbol_count(const elf_ctx *c);
const elf_symbol *elf_symbol_at(const elf_ctx *c, int i);
const elf_symbol *elf_find_symbol(const elf_ctx *c, const char *name);
const char *elf_symbol_name(const elf_ctx *c, int i);

int      elf_needed_count(const elf_ctx *c);            /* DT_NEEDED from .dynamic */
const char *elf_needed(const elf_ctx *c, int i);        /* points into .dynstr */
const char *elf_soname(const elf_ctx *c);               /* DT_SONAME or NULL */

/* Bit flags: 1 NX stack, 2 PIE, 4 RELRO, 8 BIND_NOW, 16 stack canary,
 * 32 FORTIFY, 64 RPATH/RUNPATH present. */
int      elf_security_flags(const elf_ctx *c);
char    *elf_security_text(const elf_ctx *c);  /* malloc'd "NX PIE RELRO ..." */
char    *elf_report(const elf_ctx *c);         /* malloc'd multi-line human report */

/* ------------------------------------------------------------------------- */
/* Implementation details below.  The public API above is the supported      */
/* surface; these declarations exist only so the parser can be split into    */
/* small translation units without a private header.                         */
/* ------------------------------------------------------------------------- */

enum {
    ELF_EI_NIDENT = 16,
    ELF_CLASS32 = 1,
    ELF_CLASS64 = 2,
    ELF_DATA2LSB = 1,
    ELF_DATA2MSB = 2,

    ELF_ET_NONE = 0,
    ELF_ET_REL = 1,
    ELF_ET_EXEC = 2,
    ELF_ET_DYN = 3,
    ELF_ET_CORE = 4,

    ELF_SHT_NULL = 0,
    ELF_SHT_PROGBITS = 1,
    ELF_SHT_SYMTAB = 2,
    ELF_SHT_STRTAB = 3,
    ELF_SHT_DYNAMIC = 6,
    ELF_SHT_NOBITS = 8,
    ELF_SHT_DYNSYM = 11,

    ELF_SHN_XINDEX = 0xffff,

    ELF_PT_LOAD = 1,
    ELF_PT_DYNAMIC = 2,
    ELF_PT_INTERP = 3,
    ELF_PT_GNU_STACK = 0x6474e551,
    ELF_PT_GNU_RELRO = 0x6474e552,
    ELF_PF_X = 1,

    ELF_DT_NULL = 0,
    ELF_DT_NEEDED = 1,
    ELF_DT_STRTAB = 5,
    ELF_DT_STRSZ = 10,
    ELF_DT_SONAME = 14,
    ELF_DT_RPATH = 15,
    ELF_DT_BIND_NOW = 24,
    ELF_DT_RUNPATH = 29,
    ELF_DT_FLAGS = 30,
    ELF_DT_FLAGS_1 = 0x6ffffffb,

    ELF_DF_BIND_NOW = 0x8,
    ELF_DF_1_NOW = 0x1,
    ELF_DF_1_PIE = 0x08000000,

    ELF_EM_386 = 3,
    ELF_EM_MIPS = 8,
    ELF_EM_PPC = 20,
    ELF_EM_ARM = 40,
    ELF_EM_X86_64 = 62,
    ELF_EM_AARCH64 = 183,
    ELF_EM_RISCV = 243
};

/* Internal, shared by the implementation files. */
struct elf_ctx {
    const uint8_t *data;
    size_t         size;
    uint8_t        is64;          /* ELFCLASS64 */
    uint8_t        big_endian;    /* ELFDATA2MSB */

    uint16_t       type;
    uint16_t       machine;
    uint64_t       entry;

    uint64_t       shoff;
    uint32_t       shentsize;
    uint32_t       shnum;
    uint32_t       shstrndx;
    const char    *shstr;         /* .shstrtab bytes, NULL if absent */
    size_t         shstr_size;

    uint64_t       phoff;
    uint32_t       phentsize;
    uint32_t       phnum;

    int            dynsym_idx;    /* cached table sections, -1 if absent */
    int            symtab_idx;
    int            dynamic_idx;
    const char    *dynstr;        /* cached string table bytes */
    size_t         dynstr_size;
    const char    *strtab;
    size_t         strtab_size;
    uint64_t       dynsym_off, symtab_off, dynamic_off;
    uint32_t       dynsym_entsize, dynsym_num;
    uint32_t       symtab_entsize, symtab_num;
    uint32_t       dynamic_entsize, dynamic_num;

    /* Accessor results live here so no metadata arrays are allocated. */
    elf_section    sec_scratch;
    elf_symbol     sym_scratch;
    elf_segment    seg_scratch;
};

int  elf__load_sections(elf_ctx *c);   /* 0 = malformed table */
int  elf__load_segments(elf_ctx *c);   /* 0 = malformed table */
void elf__cache_tables(elf_ctx *c);    /* best effort; missing tables are fine */
const char *elf__string_in(const char *tab, size_t tab_size, uint64_t off);
int  elf__dynamic_get(const elf_ctx *c, uint32_t i, uint64_t *tag, uint64_t *val);
uint32_t elf__dynamic_count(const elf_ctx *c);

static inline uint16_t elf__rd16(const uint8_t *p, int be)
{
    if (be)
        return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t elf__rd32(const uint8_t *p, int be)
{
    if (be)
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
               ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t elf__rd64(const uint8_t *p, int be)
{
    if (be)
        return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) |
               ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
               ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
               ((uint64_t)p[6] << 8) | (uint64_t)p[7];
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) |
           ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24) |
           ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

/* off/len fit inside a buffer of `size` bytes. */
static inline int elf__range(size_t size, uint64_t off, uint64_t len)
{
    return off <= (uint64_t)size && len <= (uint64_t)size - off;
}

#endif /* AGENT_EJ_ELF_H */
