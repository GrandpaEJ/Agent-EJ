#include "classfile.h"
#include "jvm_emit.h"
#include "formats.h"
#include "smali_pool.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

extern const char *cf_last_error(void);
extern char cf_err_buf[256];

static int mkdirs_for(const char *file)
{
    char buf[2048];
    snprintf(buf, sizeof(buf), "%s", file);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        mkdir(buf, 0755);
        *p = '/';
    }
    return 0;
}

static int write_file(const char *path, const void *data, size_t len)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    size_t w = fwrite(data, 1, len, fp);
    fclose(fp);
    return w == len ? 0 : -1;
}

static void rm_rf(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                char child[2048];
                snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
                rm_rf(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

static int make_src_dir(const char *out_dex, char *buf, size_t cap)
{
    for (int i = 0; i < 100; i++) {
        snprintf(buf, cap, "%s.src%d", out_dex, i);
        if (mkdir(buf, 0755) == 0) return 0;
    }
    return -1;
}

static void set_err(const char *m)
{
    snprintf(cf_err_buf, 256, "%s", m ? m : "");
}

int jar_to_dex(const char *in_jar, const char *out_dex, char *report, size_t cap)
{
    if (!in_jar || !out_dex) { set_err("missing path"); return -1; }
    char srcdir[2048];
    if (make_src_dir(out_dex, srcdir, sizeof(srcdir)) != 0) {
        set_err("cannot create temp source dir beside output");
        return -1;
    }
    int ok = 0, skipped = 0;
    zip_archive *za = zip_open(in_jar);
    if (za) {
        int n = zip_get_num_entries(za);
        for (int i = 0; i < n; i++) {
            const char *en = zip_get_entry_name(za, i);
            if (!en) continue;
            size_t nl = strlen(en);
            if (nl < 6 || strcmp(en + nl - 6, ".class") != 0) continue;
            size_t len = 0;
            void *data = zip_extract_entry(za, i, &len);
            if (!data) { skipped++; continue; }
            jsb sb;
            memset(&sb, 0, sizeof(sb));
            if (jvm_class_from_bytes((const uint8_t *)data, len, &sb) != 0) {
                if (getenv("EJ_CF_DEBUG"))
                    fprintf(stderr, "skip %s (%zu bytes) err=%s\n", en, len, cf_last_error());
                skipped++;
                free(data);
                jsb_free(&sb);
                continue;
            }
            free(data);
            char rel[1500], file[2048];
            snprintf(rel, sizeof(rel), "%.*s.smali", (int)(nl - 6), en);
            snprintf(file, sizeof(file), "%s/%s", srcdir, rel);
            mkdirs_for(file);
            if (write_file(file, sb.buf, sb.len) != 0) skipped++; else ok++;
            jsb_free(&sb);
        }
        zip_close(za);
    } else {
        /* allow a single .class file as input */
        FILE *fp = fopen(in_jar, "rb");
        if (!fp) { set_err("cannot open input"); rm_rf(srcdir); return -1; }
        fseek(fp, 0, SEEK_END);
        long sz = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        if (sz <= 4 || sz > 256L * 1024 * 1024) { fclose(fp); set_err("bad class file size"); rm_rf(srcdir); return -1; }
        uint8_t *buf = malloc((size_t)sz);
        if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
            free(buf); fclose(fp); set_err("read failed"); rm_rf(srcdir); return -1;
        }
        fclose(fp);
        jsb sb;
        memset(&sb, 0, sizeof(sb));
        if (jvm_class_from_bytes(buf, (size_t)sz, &sb) != 0) {
            free(buf); jsb_free(&sb);
            set_err("not a valid .class or JAR");
            rm_rf(srcdir);
            return -1;
        }
        free(buf);
        char file[2048];
        snprintf(file, sizeof(file), "%s/Class%d.smali", srcdir, 0);
        if (write_file(file, sb.buf, sb.len) != 0) skipped++; else ok++;
        jsb_free(&sb);
    }
    if (ok == 0) {
        set_err(skipped ? "no class converted" : "no .class entries found");
        rm_rf(srcdir);
        return -1;
    }
    int ndex = 0;
    int rc = smali_assemble_n(srcdir, out_dex, &ndex);
    if (rc != 0) {
        const char *se = smali_last_error();
        set_err(se && se[0] ? se : "smali assembly failed");
    }
    if (!getenv("EJ_CF_DEBUG")) rm_rf(srcdir);
    if (report) snprintf(report, cap, "%d class%s, %d skipped, %d dex",
                         ok, ok == 1 ? "" : "es", skipped, ndex);
    return rc == 0 ? 0 : -1;
}
