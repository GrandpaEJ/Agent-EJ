/* Native APK verification entry points: v1 JAR digest consistency and
 * orchestration of the ZIP, signing-block, and certificate checks. */
#define APK_VERIFY_INTERNAL
#include "apk_verify.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap && !err[0]) snprintf(err, cap, "%s", msg);
}

/* ---- v1: JAR manifest digest consistency ---------------------------------- */

static int ci_eq(const uint8_t *p, size_t n, const char *s) {
    if (strlen(s) != n) return 0;
    for (size_t i = 0; i < n; i++) {
        char a = (char)p[i], b = s[i];
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return 0;
    }
    return 1;
}

static int has_suffix(const uint8_t *p, size_t n, const char *suf) {
    size_t s = strlen(suf);
    return n >= s && ci_eq(p + n - s, s, suf);
}

static int sig_kind(const uint8_t *name, size_t n) {
    if (n < 9 || !ci_eq(name, 9, "META-INF/")) return 0;
    const uint8_t *base = name + 9;
    size_t bn = n - 9;
    if (memchr(base, '/', bn)) return 0;
    if (ci_eq(base, bn, "MANIFEST.MF")) return 1;
    if (has_suffix(base, bn, ".SF")) return 2;
    if (has_suffix(base, bn, ".RSA") || has_suffix(base, bn, ".DSA") ||
        has_suffix(base, bn, ".EC")) return 3;
    if (bn > 4 && ci_eq(base, 4, "SIG-")) return 3;
    return 0;
}

static void hash_buf(int is256, const void *p, size_t n, uint8_t *out) {
    if (is256) sha256(p, n, out);
    else sha1(p, n, out);
}

int av_verify_v1(const av_zip *z, char *err, size_t cap) {
    int mf_idx = -1, sf_count = 0, block_count = 0;
    for (uint32_t i = 0; i < z->count; i++) {
        const av_zip_entry *e = &z->entries[i];
        const uint8_t *nm = av_zip_name(z, e);
        int kind = sig_kind(nm, e->name_len);
        if (kind == 1 && mf_idx < 0) mf_idx = (int)i;
        if (kind == 2) sf_count++;
        if (kind == 3) block_count++;
    }
    if (!sf_count && !block_count) return 0;
    if (mf_idx < 0 || !block_count) {
        set_err(err, cap, "META-INF signature file without manifest/block");
        return -1;
    }
    const av_zip_entry *mfe = &z->entries[mf_idx];
    void *mf = NULL;
    size_t mf_len = 0;
    if (av_zip_extract(z, mfe, &mf, &mf_len) != 0) {
        set_err(err, cap, "could not read MANIFEST.MF");
        return -1;
    }

    int result = 1;
    for (uint32_t i = 0; i < z->count && result == 1; i++) {
        const av_zip_entry *e = &z->entries[i];
        const uint8_t *nm = av_zip_name(z, e);
        if (e->name_len && nm[e->name_len - 1] == '/') continue;
        if (sig_kind(nm, e->name_len)) continue;
        uint8_t want[64], got[32];
        size_t want_len = 0;
        int is256 = 0;
        int rc = av_mf_entry_digest(mf, mf_len, nm, e->name_len, want, &want_len, &is256);
        if (rc <= 0) {
            set_err(err, cap, "entry missing from MANIFEST.MF");
            result = rc < 0 ? -1 : 0;
            break;
        }
        if (want_len != (is256 ? 32u : 20u)) { result = -1; break; }
        void *data = NULL;
        size_t data_len = 0;
        if (av_zip_extract(z, e, &data, &data_len) != 0) { result = -1; break; }
        hash_buf(is256, data, data_len, got);
        free(data);
        if (memcmp(want, got, want_len) != 0) {
            set_err(err, cap, "v1 entry digest mismatch");
            result = 0;
            break;
        }
    }

    for (uint32_t i = 0; i < z->count && result == 1; i++) {
        const av_zip_entry *e = &z->entries[i];
        const uint8_t *nm = av_zip_name(z, e);
        if (sig_kind(nm, e->name_len) != 2) continue;
        void *sf = NULL;
        size_t sf_len = 0;
        if (av_zip_extract(z, e, &sf, &sf_len) != 0) { result = -1; break; }
        uint8_t want[64], got[32];
        size_t want_len = 0;
        int is256 = 0;
        int rc = av_sf_manifest_digest(sf, sf_len, want, &want_len, &is256);
        free(sf);
        if (rc <= 0 || want_len != (is256 ? 32u : 20u)) {
            set_err(err, cap, "bad .SF manifest digest");
            result = rc < 0 ? -1 : 0;
            break;
        }
        hash_buf(is256, mf, mf_len, got);
        if (memcmp(want, got, want_len) != 0) {
            set_err(err, cap, ".SF manifest digest mismatch");
            result = 0;
            break;
        }
    }
    free(mf);
    return result;
}

/* ---- orchestration -------------------------------------------------------- */

static int verify_mem(const uint8_t *data, size_t size, apk_verify_result *out) {
    memset(out, 0, sizeof(*out));
    out->v2 = out->v3 = out->v31 = -1;
    if (size < 22) {
        snprintf(out->error, sizeof(out->error), "file is too small to be a ZIP");
        return 0;
    }
    av_zip z;
    if (av_zip_parse(&z, data, size) != 0) {
        snprintf(out->error, sizeof(out->error), "malformed ZIP central directory");
        return 0;
    }
    out->zip_ok = av_zip_check(&z, out->error, sizeof(out->error));
    av_verify_signing_block(data, size, &z, out);
    out->v1 = av_verify_v1(&z, out->error, sizeof(out->error));
    av_zip_free(&z);
    return 0;
}

int apk_verify_mem(const uint8_t *data, size_t size, apk_verify_result *out) {
    if (!out || !data) return -1;
    return verify_mem(data, size, out);
}

int apk_verify_file(const char *path, apk_verify_result *out) {
    if (!path || !out) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) < 0) { close(fd); return -1; }
    if (st.st_size <= 0) {
        close(fd);
        memset(out, 0, sizeof(*out));
        out->v2 = out->v3 = out->v31 = -1;
        snprintf(out->error, sizeof(out->error), "empty file");
        return 0;
    }
    size_t size = (size_t)st.st_size;
    void *p = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return -1;
    int rc = verify_mem((const uint8_t *)p, size, out);
    munmap(p, size);
    return rc;
}
