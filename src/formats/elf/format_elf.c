#include "elf.h"

#include <stdlib.h>
#include <string.h>

const char *elf_type_name(const elf_ctx *c)
{
    if (!c)
        return "unknown";
    switch (c->type) {
    case ELF_ET_NONE: return "NONE";
    case ELF_ET_REL:  return "REL";
    case ELF_ET_EXEC: return "EXEC";
    case ELF_ET_DYN:  return "DYN";
    case ELF_ET_CORE: return "CORE";
    default:          return "unknown";
    }
}

const char *elf_machine_name(const elf_ctx *c)
{
    if (!c)
        return "unknown";
    switch (c->machine) {
    case 0:            return "none";
    case ELF_EM_386:   return "x86";
    case ELF_EM_MIPS:  return "MIPS";
    case ELF_EM_PPC:   return "PowerPC";
    case 21:           return "PowerPC64";
    case 2:            return "SPARC";
    case 4:            return "m68k";
    case 22:           return "s390";
    case 42:           return "SuperH";
    case 50:           return "IA-64";
    case ELF_EM_ARM:   return "ARM";
    case ELF_EM_X86_64: return "x86-64";
    case ELF_EM_AARCH64: return "AArch64";
    case ELF_EM_RISCV: return "RISC-V";
    case 258:          return "LoongArch";
    default:           return "unknown";
    }
}

int elf_class(const elf_ctx *c)
{
    if (!c)
        return 0;
    return c->is64 ? 64 : 32;
}

int elf_endian(const elf_ctx *c)
{
    return c ? c->big_endian : 0;
}

int elf_type(const elf_ctx *c)
{
    return c ? (int)c->type : 0;
}

int elf_machine(const elf_ctx *c)
{
    return c ? (int)c->machine : 0;
}

uint64_t elf_entry(const elf_ctx *c)
{
    return c ? c->entry : 0;
}

elf_ctx *elf_parse(const uint8_t *data, size_t size)
{
    if (!data)
        return NULL;
    if (size < ELF_EI_NIDENT)
        return NULL;
    if (data[0] != 0x7f || data[1] != 'E' || data[2] != 'L' || data[3] != 'F')
        return NULL;

    uint8_t cls = data[4];
    uint8_t enc = data[5];
    if ((cls != ELF_CLASS32 && cls != ELF_CLASS64) ||
        (enc != ELF_DATA2LSB && enc != ELF_DATA2MSB) || data[6] != 1)
        return NULL;

    size_t hdr = cls == ELF_CLASS64 ? 64u : 52u;
    if (size < hdr)
        return NULL;

    int be = enc == ELF_DATA2MSB;
    if (elf__rd32(data + 20, be) != 1)           /* e_version */
        return NULL;
    size_t ehsize = elf__rd16(data + (cls == ELF_CLASS64 ? 52 : 40), be);
    if (ehsize < hdr)
        return NULL;

    elf_ctx *c = calloc(1, sizeof(*c));
    if (!c)
        return NULL;

    c->data = data;
    c->size = size;
    c->is64 = cls == ELF_CLASS64;
    c->big_endian = (uint8_t)be;
    c->type = elf__rd16(data + 16, be);
    c->machine = elf__rd16(data + 18, be);

    if (c->is64) {
        c->entry = elf__rd64(data + 24, be);
        c->phoff = elf__rd64(data + 32, be);
        c->shoff = elf__rd64(data + 40, be);
        c->phentsize = elf__rd16(data + 54, be);
        c->phnum = elf__rd16(data + 56, be);
        c->shentsize = elf__rd16(data + 58, be);
        c->shnum = elf__rd16(data + 60, be);
        c->shstrndx = elf__rd16(data + 62, be);
    } else {
        c->entry = elf__rd32(data + 24, be);
        c->phoff = elf__rd32(data + 28, be);
        c->shoff = elf__rd32(data + 32, be);
        c->phentsize = elf__rd16(data + 42, be);
        c->phnum = elf__rd16(data + 44, be);
        c->shentsize = elf__rd16(data + 46, be);
        c->shnum = elf__rd16(data + 48, be);
        c->shstrndx = elf__rd16(data + 50, be);
    }

    c->dynsym_idx = -1;
    c->symtab_idx = -1;
    c->dynamic_idx = -1;

    if (!elf__load_sections(c) || !elf__load_segments(c)) {
        elf_free(c);
        return NULL;
    }
    elf__cache_tables(c);
    return c;
}

void elf_free(elf_ctx *ctx)
{
    free(ctx);   /* the input buffer belongs to the caller */
}
