#include "elf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); failures++; \
    } \
} while (0)

#define W16(p, v) do { (p)[0] = (uint8_t)(v); (p)[1] = (uint8_t)((v) >> 8); } while (0)
#define W32(p, v) do { W16((p), (uint32_t)(v)); W16((p) + 2, (uint32_t)(v) >> 16); } while (0)
#define W64(p, v) do { W32((p), (uint64_t)(v)); W32((p) + 4, (uint64_t)(v) >> 32); } while (0)
static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    struct stat st;
    if (!f)
        return NULL;
    if (stat(path, &st) != 0 || st.st_size < 0) { fclose(f); return NULL; }
    uint8_t *p = malloc((size_t)st.st_size + 1);
    if (!p || (st.st_size > 0 &&
               fread(p, 1, (size_t)st.st_size, f) != (size_t)st.st_size)) {
        free(p); fclose(f);
        return NULL;
    }
    fclose(f); *size = (size_t)st.st_size;
    return p;
}

static size_t make_elf(uint8_t *b, int cls, uint16_t type, uint16_t machine,
                       uint64_t entry)
{
    memset(b, 0, 64);
    memcpy(b, "\x7f" "ELF", 4);
    b[4] = (uint8_t)cls; b[5] = ELF_DATA2LSB; b[6] = 1;
    W16(b + 16, type); W16(b + 18, machine); W32(b + 20, 1);
    if (cls == ELF_CLASS64) {
        W64(b + 24, entry); W16(b + 52, 64); W16(b + 54, 56); W16(b + 58, 64);
    } else {
        W32(b + 24, (uint32_t)entry); W16(b + 40, 52); W16(b + 42, 32);
        W16(b + 46, 40);
    }
    return 64;
}

static void test_synthetic(void)
{
    uint8_t b[64];
    elf_ctx *c = elf_parse(b, make_elf(b, ELF_CLASS64, ELF_ET_DYN, ELF_EM_X86_64,
                                      0x401000));
    CHECK(c != NULL, "minimal ELF64 rejected");
    CHECK(c && elf_class(c) == 64 && elf_endian(c) == 0 &&
          elf_type(c) == ELF_ET_DYN && elf_machine(c) == ELF_EM_X86_64 &&
          elf_entry(c) == 0x401000, "ELF64 header fields");
    if (c) {
        CHECK(elf_section_count(c) == 0 && elf_segment_count(c) == 0 &&
              elf_symbol_count(c) == 0 && elf_needed_count(c) == 0 &&
              elf_soname(c) == NULL && elf_security_flags(c) == 0,
              "ELF64 empty-table results");
        char *r = elf_report(c);
        CHECK(r && strstr(r, "ELF64") && strstr(r, "DYN"), "ELF64 report");
        free(r);
        char *s = elf_security_text(c);
        CHECK(s && s[0] == '\0', "ELF64 security text");
        free(s);
        elf_free(c);
    }

    c = elf_parse(b, make_elf(b, ELF_CLASS32, ELF_ET_EXEC, ELF_EM_ARM, 0x8000));
    CHECK(c && elf_class(c) == 32 && elf_type(c) == ELF_ET_EXEC &&
          elf_machine(c) == ELF_EM_ARM && elf_entry(c) == 0x8000,
          "ELF32 header fields");
    if (c) elf_free(c);

    memset(b, 0, sizeof(b));               /* big-endian ELF32, ET_EXEC / PPC */
    memcpy(b, "\x7f" "ELF", 4);
    b[4] = 1; b[5] = 2; b[6] = 1; b[17] = ELF_ET_EXEC; b[19] = ELF_EM_PPC; b[23] = 1;
    b[26] = 0x80; b[41] = 52; b[43] = 32; b[47] = 40;
    c = elf_parse(b, 64);
    CHECK(c && elf_endian(c) == 1 && elf_machine(c) == ELF_EM_PPC &&
          elf_entry(c) == 0x8000, "big-endian ELF32 header fields");
    if (c) elf_free(c);

    make_elf(b, ELF_CLASS64, ELF_ET_DYN, ELF_EM_X86_64, 0);
    b[0] = 0;
    CHECK(elf_parse(b, 64) == NULL, "wrong magic accepted");
    make_elf(b, ELF_CLASS64, ELF_ET_DYN, ELF_EM_X86_64, 0);
    b[4] = 3;
    CHECK(elf_parse(b, 64) == NULL, "bad class accepted");
    make_elf(b, ELF_CLASS64, ELF_ET_DYN, ELF_EM_X86_64, 0);
    CHECK(elf_parse(b, 52) == NULL && elf_parse(b, 10) == NULL &&
          elf_parse(NULL, 0) == NULL, "truncated/NULL buffer accepted");
}

static void exercise(elf_ctx *c)
{
    (void)elf_class(c); (void)elf_endian(c); (void)elf_type(c);
    (void)elf_machine(c); (void)elf_type_name(c); (void)elf_machine_name(c);
    (void)elf_entry(c);

    int ns = elf_section_count(c);
    for (int i = 0; i < ns; i++) {
        const elf_section *s = elf_section_at(c, i);
        if (s) (void)strlen(s->name);
    }
    int np = elf_segment_count(c);
    for (int i = 0; i < np; i++) {
        const elf_segment *s = elf_segment_at(c, i);
        if (s) (void)s->filesz;
    }
    int syms = elf_symbol_count(c);
    for (int i = 0; i < syms; i++) {
        const elf_symbol *s = elf_symbol_at(c, i);
        if (s) (void)strlen(s->name);
    }
    int nd = elf_needed_count(c);
    for (int i = 0; i < nd; i++) {
        const char *s = elf_needed(c, i);
        if (s) (void)strlen(s);
    }
    const char *so = elf_soname(c);
    if (so) (void)strlen(so);
    (void)elf_security_flags(c);
    free(elf_security_text(c));
    free(elf_report(c));
}

static void test_real(const char *path)
{
    size_t size = 0;
    uint8_t *data = read_file(path, &size);
    if (!data) {
        printf("skip: %s not found\n", path);
        return;
    }
    elf_ctx *c = elf_parse(data, size);
    CHECK(c != NULL, "%s: parse failed", path);
    if (!c) { free(data); return; }

    int ns = elf_section_count(c), syms = elf_symbol_count(c);
    CHECK(elf_class(c) == 64, "%s: class", path);
    CHECK(ns > 0 && elf_find_section(c, ".text") != NULL, "%s: .text", path);
    CHECK(syms > 0, "%s: symbols", path);
    int sf = elf_security_flags(c);
    CHECK(sf >= 0 && !(sf & ~127), "%s: security=%d", path, sf);
    int nd = elf_needed_count(c);
    CHECK(nd >= 0, "%s: needed", path);
    char *rep = elf_report(c);
    CHECK(rep && rep[0] && strstr(rep, "ELF64"), "%s: report", path);
    free(rep);

    for (int i = 0; i < ns; i++) {
        const elf_section *s = elf_section_at(c, i);
        CHECK(s != NULL, "%s: section %d", path, i);
        if (!s) break;
        (void)strlen(s->name);
    }
    for (int i = 0; i < syms; i++) {
        const elf_symbol *s = elf_symbol_at(c, i);
        CHECK(s != NULL, "%s: symbol %d", path, i);
        if (!s) break;
        (void)strlen(s->name);
    }
    for (int i = 0; i < nd; i++) {
        const char *lib = elf_needed(c, i);
        CHECK(lib != NULL, "%s: needed %d", path, i);
        if (lib) (void)strlen(lib);
    }
    if (syms > 0) {
        const elf_symbol *s0 = elf_symbol_at(c, 0);
        CHECK(s0 != NULL, "%s: first symbol", path);
        if (s0) {
            const char *name = s0->name;
            CHECK(strcmp(elf_symbol_name(c, 0), name) == 0, "%s: name", path);
            if (name[0])
                CHECK(elf_find_symbol(c, name) != NULL, "%s: find %s", path, name);
        }
    }
    elf_free(c);
    free(data);
    printf("ok: %s\n", path);
}

static void try_parse(const uint8_t *p, size_t n)
{
    elf_ctx *c = elf_parse(p, n);
    if (c) { exercise(c); elf_free(c); }
}
static void try_trunc(const uint8_t *full, size_t n)
{
    uint8_t *p = malloc(n ? n : 1);
    if (!p) return;
    if (n) memcpy(p, full, n);
    try_parse(p, n);
    free(p);
}
static void fuzz_file(const char *path)
{
    size_t size = 0;
    uint8_t *full = read_file(path, &size);
    if (!full) {
        printf("skip fuzz: %s not found\n", path);
        return;
    }
    size_t upto = size < 4096 ? size : 4096;
    for (size_t n = 0; n <= upto; n++) try_trunc(full, n);
    for (int k = 0; k <= 160; k++) try_trunc(full, size * (size_t)k / 160);

    uint8_t *p = malloc(size ? size : 1);
    if (p) {
        static const uint8_t vals[] = { 0, 0xff, 0x7f, 1 };
        memcpy(p, full, size);
        size_t lim = size < 64 ? size : 64;
        for (size_t pos = 0; pos < lim; pos++) {
            uint8_t orig = p[pos];
            for (size_t v = 0; v < sizeof(vals); v++) {
                if (vals[v] == orig) continue;
                p[pos] = vals[v];
                try_parse(p, size);
            }
            p[pos] = orig;
        }
        for (int k = 0; k < 128; k++) {
            size_t pos = size * (size_t)k / 128;
            if (pos >= size) break;
            p[pos] ^= 0xff;
            try_parse(p, size);
            p[pos] ^= 0xff;
        }
        free(p);
    }
    free(full);
    printf("ok: fuzz %s\n", path);
}
int main(void)
{
    test_synthetic();
    test_real("/bin/ls");
    test_real("/usr/bin/gcc");
    fuzz_file("/bin/ls");
    if (failures) { printf("FAIL: %d check(s) failed\n", failures); return 1; }
    printf("ok: all ELF tests passed\n"); return 0;
}
