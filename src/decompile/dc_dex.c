#include "decompile.h"
#include "dc_internal.h"
#include "formats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char dc_err_buf[256];

const char *dc_last_error(void) { return dc_err_buf; }

static void set_err(const char *m)
{
    snprintf(dc_err_buf, sizeof(dc_err_buf), "%s", m ? m : "");
}

static int relpath_for(const char *descriptor, char *out, size_t cap)
{
    size_t n = descriptor ? strlen(descriptor) : 0;
    if (n < 3 || descriptor[0] != 'L' || descriptor[n - 1] != ';') return -1;
    char internal[1024];
    size_t m = n - 2;
    if (m >= sizeof(internal)) return -1;
    memcpy(internal, descriptor + 1, m);
    internal[m] = '\0';
    size_t j = 0;
    char seg[256];
    size_t sl = 0;
    for (size_t i = 0; ; i++) {
        char ch = internal[i];
        if (ch == '/' || ch == '\0') {
            seg[sl] = '\0';
            char id[256];
            dc_ident(seg, id, sizeof(id));
            size_t l = strlen(id);
            if (j + l + 8 >= cap) return -1;
            memcpy(out + j, id, l);
            j += l;
            if (ch == '/') out[j++] = '/';
            sl = 0;
            if (ch == '\0') break;
            continue;
        }
        if (sl + 1 < sizeof(seg)) seg[sl++] = ch;
    }
    strcpy(out + j, ".java");
    return 0;
}

int decompile_dex(const char *dex_path, const char *out_dir, char *report, size_t cap)
{
    if (!dex_path || !out_dir) { set_err("missing path"); return -1; }
    FILE *fp = fopen(dex_path, "rb");
    if (!fp) { set_err("cannot open dex file"); return -1; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 512L * 1024 * 1024) {
        fclose(fp);
        set_err("bad dex size");
        return -1;
    }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) { fclose(fp); set_err("out of memory"); return -1; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        fclose(fp);
        free(buf);
        set_err("read failed");
        return -1;
    }
    fclose(fp);
    dex_ctx *d = dex_parse(buf, (size_t)sz);
    if (!d) {
        free(buf);
        set_err("invalid DEX image");
        return -1;
    }
    uint32_t n = dex_class_count(d);
    int ncls = 0, nskipc = 0, nmet = 0, nskipm = 0;
    for (uint32_t i = 0; i < n; i++) {
        char *smali = dex_to_smali_class(d, i);
        if (!smali) { nskipc++; continue; }
        smali_ctx_def_t sc;
        memset(&sc, 0, sizeof(sc));
        if (parse_smali_file_content(&sc, smali) != 0 || sc.class_count == 0) {
            smali_ctx_free(&sc);
            free(smali);
            nskipc++;
            continue;
        }
        char why[64] = "";
        int nm = 0, ns = 0;
        char *src = dc_class_source(&sc.classes[0], &nm, &ns, why, sizeof(why));
        char rel[1024];
        int have_rel = src ? relpath_for(sc.classes[0].descriptor, rel, sizeof(rel)) : -1;
        smali_ctx_free(&sc);
        free(smali);
        if (!src || have_rel != 0) {
            free(src);
            nskipc++;
            continue;
        }
        if (dc_write_class_file(out_dir, rel, src, strlen(src)) != 0) {
            free(src);
            dex_free(d);
            free(buf);
            set_err("cannot write output file");
            return -1;
        }
        free(src);
        ncls++;
        nmet += nm;
        nskipm += ns;
    }
    dex_free(d);
    free(buf);
    if (report)
        snprintf(report, cap, "%d classes, %d methods, %d skipped, %d skipped classes",
                 ncls, nmet, nskipm, nskipc);
    if (ncls == 0 && n > 0) {
        set_err("no class could be decompiled");
        return -1;
    }
    return 0;
}
