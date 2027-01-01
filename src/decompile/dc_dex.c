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

static int is_classes_dex(const char *n)
{
    if (!n || strncmp(n, "classes", 7) != 0) return 0;
    const char *p = n + 7;
    while (*p >= '0' && *p <= '9') p++;
    return strcmp(p, ".dex") == 0;
}

static int has_ext_ci(const char *path, const char *ext)
{
    size_t pl = strlen(path), el = strlen(ext);
    if (pl < el) return 0;
    for (size_t i = 0; i < el; i++) {
        char a = path[pl - el + i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

static uint8_t *read_file(const char *path, size_t *out_sz)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 512L * 1024 * 1024) { fclose(fp); return NULL; }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) { fclose(fp); return NULL; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        fclose(fp);
        free(buf);
        return NULL;
    }
    fclose(fp);
    *out_sz = (size_t)sz;
    return buf;
}

/* An APK (or plain ZIP) decompiles every classes*.dex entry into out_dir. */
static int decompile_apk(const char *path, const char *out_dir, char *report,
                         size_t cap)
{
    zip_archive *za = zip_open(path);
    if (!za) { set_err("cannot open archive"); return -1; }
    int entries = zip_get_num_entries(za);
    int ndex = 0, ncls = 0, nskipc = 0, nmet = 0, nskipm = 0;
    for (int i = 0; i < entries; i++) {
        const char *nm = zip_get_entry_name(za, i);
        if (!is_classes_dex(nm)) continue;
        size_t esz = 0;
        void *data = zip_extract_entry(za, i, &esz);
        if (!data) continue;
        if (dc_decompile_image(data, esz, out_dir, &ncls, &nskipc, &nmet, &nskipm) != 0) {
            free(data);
            continue;
        }
        free(data);
        ndex++;
    }
    zip_close(za);
    if (ndex == 0) { set_err("no classes*.dex in archive"); return -1; }
    if (report)
        snprintf(report, cap,
                 "%d classes, %d methods, %d skipped, %d skipped classes (%d dex)",
                 ncls, nmet, nskipm, nskipc, ndex);
    if (ncls == 0) { set_err("no class could be decompiled"); return -1; }
    return 0;
}

int decompile_dex(const char *dex_path, const char *out_dir, char *report, size_t cap)
{
    if (!dex_path || !out_dir) { set_err("missing path"); return -1; }
    dc_err_buf[0] = '\0';
    if (has_ext_ci(dex_path, ".apk") || has_ext_ci(dex_path, ".zip"))
        return decompile_apk(dex_path, out_dir, report, cap);
    size_t sz = 0;
    uint8_t *buf = read_file(dex_path, &sz);
    if (!buf) { set_err("cannot read dex file"); return -1; }
    int ncls = 0, nskipc = 0, nmet = 0, nskipm = 0;
    int rc = dc_decompile_image(buf, sz, out_dir, &ncls, &nskipc, &nmet, &nskipm);
    free(buf);
    if (rc != 0) { set_err("invalid DEX image"); return -1; }
    if (report)
        snprintf(report, cap, "%d classes, %d methods, %d skipped, %d skipped classes",
                 ncls, nmet, nskipm, nskipc);
    if (ncls == 0) {
        set_err("no class could be decompiled");
        return -1;
    }
    return 0;
}
