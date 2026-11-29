/* Deterministic TAR writer: sorted tree walk, ustar prefix splitting, GNU
 * long-name records, 0600 files / 0700 directories, optional gzip wrapper. */
#define _XOPEN_SOURCE 700
#include "archive.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TBLK 512u
#define TPATH 4096

static int write_all(int fd, const void *buf, size_t n) {
    const uint8_t *p = buf;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += (size_t)w;
        n -= (size_t)w;
    }
    return 0;
}

static void put_octal(uint8_t *p, size_t n, uint64_t v) {
    for (size_t i = n - 1; i-- > 0;) {
        p[i] = (uint8_t)('0' + (v & 7));
        v >>= 3;
    }
    p[n - 1] = '\0';
}

static void put_base256(uint8_t *p, size_t n, uint64_t v) {
    memset(p, 0, n);
    p[0] = 0x80;
    for (size_t i = n; i-- > 1;) {
        p[i] = (uint8_t)(v & 0xff);
        v >>= 8;
    }
}

static void put_size(uint8_t *p, uint64_t v) {
    if (v < ((uint64_t)1 << 33)) put_octal(p, 12, v);
    else put_base256(p, 12, v);
}

static void put_str(uint8_t *p, size_t cap, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n > cap) n = cap;
    if (n) memcpy(p, s, n);
}

static void make_header(uint8_t *h, const char *name, const char *prefix,
                        uint64_t size, char type, const char *link, unsigned mode) {
    memset(h, 0, TBLK);
    put_str(h, 100, name);
    put_octal(h + 100, 8, mode & 0777);
    put_octal(h + 108, 8, 0);
    put_octal(h + 116, 8, 0);
    put_size(h + 124, size);
    put_octal(h + 136, 12, 0);
    memset(h + 148, ' ', 8);
    h[156] = (uint8_t)type;
    put_str(h + 157, 100, link ? link : "");
    memcpy(h + 257, "ustar", 6);
    h[263] = '0';
    h[264] = '0';
    put_octal(h + 329, 8, 0);
    put_octal(h + 337, 8, 0);
    put_str(h + 345, 155, prefix);
    uint64_t sum = 0;
    for (size_t i = 0; i < TBLK; i++) sum += h[i];
    for (int i = 0; i < 6; i++) h[153 - i] = (uint8_t)('0' + ((sum >> (3 * i)) & 7));
    h[154] = '\0';
    h[155] = ' ';
}

static int split_name(const char *rel, char *prefix, char *name) {
    size_t n = strlen(rel);
    if (n <= 100) {
        memcpy(name, rel, n + 1);
        prefix[0] = '\0';
        return 0;
    }
    int best = -1;
    for (size_t i = 1; i < n; i++)
        if (rel[i] == '/' && i <= 155 && n - i - 1 <= 100) best = (int)i;
    if (best < 0) return -1;
    memcpy(prefix, rel, (size_t)best);
    prefix[best] = '\0';
    memcpy(name, rel + best + 1, n - (size_t)best);
    return 0;
}

static int write_longname(int fd, char type, const char *s) {
    uint8_t h[TBLK];
    size_t n = strlen(s) + 1;
    make_header(h, "././@LongLink", "", n, type, "", 0600);
    size_t pad = (TBLK - (n % TBLK)) % TBLK;
    static const uint8_t zeros[TBLK] = {0};
    if (write_all(fd, h, TBLK) != 0 || write_all(fd, s, n) != 0 ||
        write_all(fd, zeros, pad) != 0) return -1;
    return 0;
}

static int write_file_data(int fd, const char *path, uint64_t size) {
    int in = open(path, O_RDONLY);
    if (in < 0) return -1;
    uint8_t buf[32768];
    uint64_t left = size;
    int ok = 1;
    while (left) {
        size_t want = left < sizeof(buf) ? (size_t)left : sizeof(buf);
        ssize_t r = read(in, buf, want);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { ok = 0; break; }
        if (r == 0) { memset(buf, 0, want); r = (ssize_t)want; }
        if (write_all(fd, buf, (size_t)r) != 0) { ok = 0; break; }
        left -= (uint64_t)r;
    }
    if (close(in) != 0) ok = 0;
    static const uint8_t zeros[TBLK] = {0};
    size_t pad = (size_t)((TBLK - (size % TBLK)) % TBLK);
    return ok && write_all(fd, zeros, pad) == 0 ? 0 : -1;
}

static int write_entry(int fd, const char *rel, const char *full,
                       const struct stat *st) {
    char drel[TPATH], name[101], prefix[156];
    int dir = S_ISDIR(st->st_mode);
    int n = snprintf(drel, sizeof(drel), dir ? "%s/" : "%s", rel);
    if (n < 0 || (size_t)n >= sizeof(drel)) return -1;
    if (split_name(drel, prefix, name) != 0) {
        if (write_longname(fd, 'L', drel) != 0) return -1;
        const char *base = strrchr(drel, '/');
        base = base ? base + 1 : drel;
        size_t bl = strlen(base);
        if (bl > 100) bl = 100;
        memcpy(name, base, bl);
        name[bl] = '\0';
        prefix[0] = '\0';
    }
    uint8_t h[TBLK];
    uint64_t size = dir ? 0 : (uint64_t)st->st_size;
    make_header(h, name, prefix, size, dir ? '5' : '0', "", dir ? 0700 : 0600);
    if (write_all(fd, h, TBLK) != 0) return -1;
    return dir ? 0 : write_file_data(fd, full, size);
}

static int not_dot(const struct dirent *d) {
    return strcmp(d->d_name, ".") != 0 && strcmp(d->d_name, "..") != 0;
}

static int name_order(const struct dirent **a, const struct dirent **b) {
    return strcmp((*a)->d_name, (*b)->d_name);
}

static int walk(int fd, const char *root, const char *rel, int depth) {
    if (depth > 64) return -1;
    char dir[TPATH];
    int n = rel[0] ? snprintf(dir, sizeof(dir), "%s/%s", root, rel)
                   : snprintf(dir, sizeof(dir), "%s", root);
    if (n < 0 || (size_t)n >= sizeof(dir)) return -1;
    struct dirent **list = NULL;
    int cnt = scandir(dir, &list, not_dot, name_order), rc = 0;
    if (cnt < 0) return -1;
    for (int i = 0; i < cnt; i++) {
        char child[TPATH], full[TPATH];
        int a = rel[0] ? snprintf(child, sizeof(child), "%s/%s", rel, list[i]->d_name)
                       : snprintf(child, sizeof(child), "%s", list[i]->d_name);
        int b = snprintf(full, sizeof(full), "%s/%s", dir, list[i]->d_name);
        if (a < 0 || (size_t)a >= sizeof(child) || b < 0 || (size_t)b >= sizeof(full)) {
            rc = -1;
            break;
        }
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (write_entry(fd, child, full, &st) != 0 ||
                walk(fd, root, child, depth + 1) != 0) { rc = -1; break; }
        } else if (S_ISREG(st.st_mode)) {
            if (write_entry(fd, child, full, &st) != 0) { rc = -1; break; }
        }
    }
    for (int i = 0; i < cnt; i++) free(list[i]);
    free(list);
    return rc;
}

static int out_inside(const char *dir, const char *out) {
    char d[TPATH], o[TPATH], tmp[TPATH], p[TPATH], *slash;
    if (!realpath(dir, d)) return 0;
    if (!realpath(out, o)) {
        if (snprintf(tmp, sizeof(tmp), "%s", out) >= (int)sizeof(tmp)) return 0;
        slash = strrchr(tmp, '/');
        if (slash) { *slash = '\0'; if (!tmp[0]) strcpy(tmp, "/"); }
        else strcpy(tmp, ".");
        if (!realpath(tmp, p)) return 0;
        if (snprintf(o, sizeof(o), "%s/%s", p, slash ? slash + 1 : out) >= (int)sizeof(o))
            return 0;
    }
    size_t n = strlen(d);
    if (n == 1 && d[0] == '/') return 1;
    return strncmp(o, d, n) == 0 && (o[n] == '/' || o[n] == '\0');
}

int tar_create(const char *dir, const char *out_tar, int gzip) {
    struct stat st;
    if (!dir || !out_tar || stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    if (out_inside(dir, out_tar)) return -1;
    char tmp[TPATH + 16];
    if (snprintf(tmp, sizeof(tmp), "%s.tmpXXXXXX", out_tar) >= (int)sizeof(tmp))
        return -1;
    int fd = mkstemp(tmp);
    if (fd < 0) return -1;
    int ok = fchmod(fd, 0600) == 0 && walk(fd, dir, "", 0) == 0;
    static const uint8_t end[TBLK * 2] = {0};
    if (ok && write_all(fd, end, sizeof(end)) != 0) ok = 0;
    if (close(fd) != 0) ok = 0;
    if (ok) {
        if (gzip) {
            ok = gzip_compress_file(tmp, out_tar) == 0;
            unlink(tmp);
        } else {
            ok = rename(tmp, out_tar) == 0;
        }
    }
    if (!ok) unlink(tmp);
    return ok ? 0 : -1;
}
