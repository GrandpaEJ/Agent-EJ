#include "decompile.h"
#include "dc_internal.h"
#include "formats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Decompile every class of one DEX image into out_dir.  Counts accumulate. */
int dc_decompile_image(const uint8_t *buf, size_t sz, const char *out_dir,
                       int *ncls, int *nskipc, int *nmet, int *nskipm)
{
    dex_ctx *d = dex_parse(buf, sz);
    if (!d) return -1;
    uint32_t n = dex_class_count(d);
    for (uint32_t i = 0; i < n; i++) {
        char *smali = dex_to_smali_class(d, i);
        if (!smali) { (*nskipc)++; continue; }
        smali_ctx_def_t sc;
        memset(&sc, 0, sizeof(sc));
        if (parse_smali_file_content(&sc, smali) != 0 || sc.class_count == 0) {
            smali_ctx_free(&sc);
            free(smali);
            (*nskipc)++;
            continue;
        }
        char why[64] = "";
        int nm = 0, ns = 0;
        char *src = dc_class_source(&sc.classes[0], &nm, &ns, why, sizeof(why));
        char rel[1024];
        int have_rel = src ? dc_class_relpath(sc.classes[0].descriptor, rel, sizeof(rel)) : -1;
        smali_ctx_free(&sc);
        free(smali);
        if (!src || have_rel != 0) {
            free(src);
            (*nskipc)++;
            continue;
        }
        if (dc_write_class_file(out_dir, rel, src, strlen(src)) != 0) {
            free(src);
            dex_free(d);
            return -1;
        }
        free(src);
        (*ncls)++;
        *nmet += nm;
        *nskipm += ns;
    }
    dex_free(d);
    return 0;
}
