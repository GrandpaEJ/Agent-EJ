/* First-class ELF tools: elf_info, elf_symbols, elf_needed.  The strings
 * scanner and input/JSON helpers live in tool_elf_util.c. */
#include "cJSON.h"
#include "elf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct elf_src;
extern struct elf_src *elf_src_open(cJSON *args, char *err, size_t cap);
extern void elf_src_free(struct elf_src *s);
extern const uint8_t *elf_src_data(const struct elf_src *s);
extern size_t elf_src_size(const struct elf_src *s);
extern const char *elf_src_path(const struct elf_src *s);
extern const char *elf_src_entry(const struct elf_src *s);
extern const char *elf_str_arg(cJSON *args, const char *key);
extern int elf_int_arg(cJSON *args, const char *key, int def, int lo, int hi);
extern void elf_name(const char *src, char *dst, size_t cap);
extern char *elf_json_error(const char *fmt, ...);
extern char *elf_json_take(cJSON *o);
extern char *execute_elf_strings(cJSON *args);

static void add_needed(cJSON *o, const elf_ctx *ctx)
{
    int count = elf_needed_count(ctx), show = count > 4096 ? 4096 : count;
    cJSON *arr = cJSON_CreateArray();
    char buf[512];
    if (!arr) return;
    for (int i = 0; i < show; i++) {
        elf_name(elf_needed(ctx, i), buf, sizeof(buf));
        cJSON_AddItemToArray(arr, cJSON_CreateString(buf));
    }
    cJSON_AddItemToObject(o, "needed", arr);
}

static void add_sections(cJSON *o, const elf_ctx *ctx)
{
    int count = elf_section_count(ctx), show = count > 512 ? 512 : count;
    cJSON *arr = cJSON_CreateArray();
    if (!arr) return;
    for (int i = 0; i < show; i++) {
        const elf_section *sp = elf_section_at(ctx, i);
        if (!sp) break;
        elf_section sec = *sp;          /* scratch slot: copy immediately */
        char name[512];
        elf_name(sec.name, name, sizeof(name));
        cJSON *e = cJSON_CreateObject();
        if (!e) break;
        cJSON_AddNumberToObject(e, "idx", i);
        cJSON_AddStringToObject(e, "name", name);
        cJSON_AddNumberToObject(e, "type", (double)sec.sh_type);
        cJSON_AddNumberToObject(e, "addr", (double)sec.addr);
        cJSON_AddNumberToObject(e, "offset", (double)sec.offset);
        cJSON_AddNumberToObject(e, "size", (double)sec.size);
        cJSON_AddNumberToObject(e, "flags", (double)sec.flags);
        cJSON_AddItemToArray(arr, e);
    }
    cJSON_AddItemToObject(o, "section_list", arr);
}

char *execute_elf_info(cJSON *args)
{
    char err[1024], hex[32], soname[512], secbuf[512];
    struct elf_src *src = elf_src_open(args, err, sizeof(err));
    if (!src) return elf_json_error("%s", err);
    const char *path = elf_src_path(src), *entry = elf_src_entry(src);
    elf_ctx *ctx = elf_parse(elf_src_data(src), elf_src_size(src));
    if (!ctx) {
        elf_src_free(src);
        if (entry[0])
            return elf_json_error("Not a valid ELF entry %s in %s", entry, path);
        return elf_json_error("Not a valid ELF file: %s", path);
    }
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        elf_free(ctx);
        elf_src_free(src);
        return elf_json_error("Out of memory");
    }
    snprintf(hex, sizeof(hex), "0x%llx", (unsigned long long)elf_entry(ctx));
    elf_name(elf_soname(ctx), soname, sizeof(soname));
    char *security = elf_security_text(ctx), *report = elf_report(ctx);
    elf_name(security, secbuf, sizeof(secbuf));
    for (char *p = report; p && *p; p++) { unsigned char c = (unsigned char)*p; if ((c < 0x20 && c != '\n' && c != '\t') || c >= 0x7f) *p = '?'; }
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddStringToObject(o, "path", path);
    cJSON_AddStringToObject(o, "entry", entry);
    cJSON_AddNumberToObject(o, "class", elf_class(ctx));
    cJSON_AddStringToObject(o, "endian", elf_endian(ctx) ? "big" : "little");
    cJSON_AddStringToObject(o, "type", elf_type_name(ctx));
    cJSON_AddStringToObject(o, "machine", elf_machine_name(ctx));
    cJSON_AddStringToObject(o, "entry_addr", hex);
    cJSON_AddNumberToObject(o, "sections", elf_section_count(ctx));
    cJSON_AddNumberToObject(o, "segments", elf_segment_count(ctx));
    cJSON_AddNumberToObject(o, "symbols", elf_symbol_count(ctx));
    add_needed(o, ctx);
    cJSON_AddStringToObject(o, "soname", soname);
    cJSON_AddStringToObject(o, "security", secbuf);
    cJSON_AddStringToObject(o, "report", report ? report : "");
    add_sections(o, ctx);
    free(security);
    free(report);
    elf_free(ctx);
    elf_src_free(src);
    return elf_json_take(o);
}

static const char *bind_name(uint8_t b)
{
    switch (b) {
    case 0: return "LOCAL";
    case 1: return "GLOBAL";
    case 2: return "WEAK";
    case 10: return "UNIQUE";
    default: return "OTHER";
    }
}

static const char *sym_type_name(uint8_t t)
{
    switch (t) {
    case 0: return "NOTYPE";
    case 1: return "OBJECT";
    case 2: return "FUNC";
    case 3: return "SECTION";
    case 4: return "FILE";
    case 5: return "COMMON";
    case 6: return "TLS";
    case 10: return "IFUNC";
    default: return "OTHER";
    }
}

static int bind_code(const char *s)
{
    if (!s) return -1;
    if (!strcasecmp(s, "LOCAL")) return 0;
    if (!strcasecmp(s, "GLOBAL")) return 1;
    if (!strcasecmp(s, "WEAK")) return 2;
    if (!strcasecmp(s, "UNIQUE") || !strcasecmp(s, "GNU_UNIQUE")) return 10;
    return -2;
}

static int sym_type_code(const char *s)
{
    if (!s) return -1;
    if (!strcasecmp(s, "NOTYPE")) return 0;
    if (!strcasecmp(s, "OBJECT")) return 1;
    if (!strcasecmp(s, "FUNC") || !strcasecmp(s, "FUNCTION")) return 2;
    if (!strcasecmp(s, "SECTION")) return 3;
    if (!strcasecmp(s, "FILE")) return 4;
    if (!strcasecmp(s, "COMMON")) return 5;
    if (!strcasecmp(s, "TLS")) return 6;
    if (!strcasecmp(s, "IFUNC") || !strcasecmp(s, "GNU_IFUNC")) return 10;
    return -2;
}

char *execute_elf_symbols(cJSON *args)
{
    const char *name = elf_str_arg(args, "name");
    int bcode = bind_code(elf_str_arg(args, "bind"));
    int tcode = sym_type_code(elf_str_arg(args, "type"));
    int limit = elf_int_arg(args, "limit", 2000, 1, 50000);
    if (bcode == -2)
        return elf_json_error("Invalid bind filter (LOCAL, GLOBAL, WEAK, UNIQUE)");
    if (tcode == -2)
        return elf_json_error("Invalid symbol type filter (NOTYPE, OBJECT, FUNC, ...)");
    char err[1024];
    struct elf_src *src = elf_src_open(args, err, sizeof(err));
    if (!src) return elf_json_error("%s", err);
    elf_ctx *ctx = elf_parse(elf_src_data(src), elf_src_size(src));
    if (!ctx) {
        elf_src_free(src);
        return elf_json_error("Not a valid ELF file");
    }
    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        elf_free(ctx);
        elf_src_free(src);
        return elf_json_error("Out of memory");
    }
    int total = 0, emitted = 0, nsyms = elf_symbol_count(ctx);
    for (int i = 0; i < nsyms; i++) {
        const elf_symbol *sp = elf_symbol_at(ctx, i);
        if (!sp) continue;
        elf_symbol s = *sp;             /* scratch slot: copy immediately */
        if ((bcode >= 0 && s.bind != bcode) || (tcode >= 0 && s.type != tcode))
            continue;
        if (name && !strstr(s.name ? s.name : "", name)) continue;
        total++;
        if (emitted >= limit) continue;
        char sym[1024], line[1408];
        elf_name(s.name, sym, sizeof(sym));
        snprintf(line, sizeof(line), "%s\t%s\t0x%llx\t%llu\t%s",
                 bind_name(s.bind), sym_type_name(s.type),
                 (unsigned long long)s.value, (unsigned long long)s.size, sym);
        cJSON_AddItemToArray(arr, cJSON_CreateString(line));
        emitted++;
    }
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        cJSON_Delete(arr);
        elf_free(ctx);
        elf_src_free(src);
        return elf_json_error("Out of memory");
    }
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddNumberToObject(o, "count", emitted);
    cJSON_AddNumberToObject(o, "total", total);
    cJSON_AddItemToObject(o, "symbols", arr);
    elf_free(ctx);
    elf_src_free(src);
    return elf_json_take(o);
}

char *execute_elf_needed(cJSON *args)
{
    char err[1024];
    struct elf_src *src = elf_src_open(args, err, sizeof(err));
    if (!src) return elf_json_error("%s", err);
    elf_ctx *ctx = elf_parse(elf_src_data(src), elf_src_size(src));
    if (!ctx) {
        elf_src_free(src);
        return elf_json_error("Not a valid ELF file");
    }
    int count = elf_needed_count(ctx), show = count > 4096 ? 4096 : count;
    cJSON *o = cJSON_CreateObject(), *arr = cJSON_CreateArray();
    if (!o || !arr) {
        cJSON_Delete(o);
        cJSON_Delete(arr);
        elf_free(ctx);
        elf_src_free(src);
        return elf_json_error("Out of memory");
    }
    char soname[512], buf[512];
    elf_name(elf_soname(ctx), soname, sizeof(soname));
    for (int i = 0; i < show; i++) {
        elf_name(elf_needed(ctx, i), buf, sizeof(buf));
        cJSON_AddItemToArray(arr, cJSON_CreateString(buf));
    }
    cJSON_AddNumberToObject(o, "status", 0);
    cJSON_AddStringToObject(o, "soname", soname);
    cJSON_AddItemToObject(o, "needed", arr);
    cJSON_AddNumberToObject(o, "count", show);
    if (count > show) cJSON_AddBoolToObject(o, "truncated", 1);
    elf_free(ctx);
    elf_src_free(src);
    return elf_json_take(o);
}
