/* Shared filesystem primitives for archive extraction: path validation,
 * symlink-safe parent creation, atomic writes and read-only mappings. */
#define _XOPEN_SOURCE 700
#include "archive.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#define PATH_MAX_LOCAL 4096

int archive_mkdirs(const char *path, unsigned mode) {
    char tmp[PATH_MAX_LOCAL];
    size_t n = path ? strlen(path) : 0;
    if (n == 0 || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        struct stat st;
        if (mkdir(tmp, (mode_t)mode) != 0 &&
            (errno != EEXIST || stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)))
            return -1;
        *p = '/';
    }
    struct stat st;
    if (mkdir(tmp, (mode_t)mode) != 0 &&
        (errno != EEXIST || stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)))
        return -1;
    return chmod(tmp, (mode_t)mode) == 0 ? 0 : -1;
}

int archive_map_file(const char *path, uint8_t **data, size_t *size) {
    *data = NULL;
    *size = 0;
    if (!path) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0 || !S_ISREG(st.st_mode) ||
        (uintmax_t)st.st_size > SIZE_MAX) {
        close(fd);
        return -1;
    }
    if (st.st_size == 0) {
        close(fd);
        return 0;
    }
    void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return -1;
    *data = m;
    *size = (size_t)st.st_size;
    return 0;
}

void archive_unmap_file(uint8_t *data, size_t size) {
    if (data && size) munmap(data, size);
}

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

int archive_write_atomic(const char *path, const void *data, size_t size) {
    char tmp[PATH_MAX_LOCAL + 16];
    if (!path || snprintf(tmp, sizeof(tmp), "%s.tmpXXXXXX", path) >= (int)sizeof(tmp))
        return -1;
    int fd = mkstemp(tmp);
    if (fd < 0) return -1;
    int ok = fchmod(fd, 0600) == 0 && write_all(fd, data, size) == 0;
    if (close(fd) != 0) ok = 0;
    if (ok && rename(tmp, path) == 0) return 0;
    unlink(tmp);
    return -1;
}

/* Absolute, drive-letter, backslash and ".." paths are never joined below a
 * destination root.  Empty names are rejected too. */
static int name_unsafe(const char *name) {
    if (!name || !*name) return 1;
    if (name[0] == '/' || name[0] == '\\') return 1;
    if (((name[0] >= 'A' && name[0] <= 'Z') ||
         (name[0] >= 'a' && name[0] <= 'z')) && name[1] == ':') return 1;
    if (strchr(name, '\\')) return 1;
    for (const char *p = name; *p;) {
        while (*p == '/') p++;
        const char *s = p;
        while (*p && *p != '/') p++;
        if (p - s == 2 && s[0] == '.' && s[1] == '.') return 1;
    }
    return 0;
}

static int link_unsafe(const char *target) {
    if (!target || !*target || target[0] == '/' || strchr(target, '\\')) return 1;
    if (((target[0] >= 'A' && target[0] <= 'Z') ||
         (target[0] >= 'a' && target[0] <= 'z')) && target[1] == ':') return 1;
    for (const char *p = target; *p;) {
        while (*p == '/') p++;
        const char *s = p;
        while (*p && *p != '/') p++;
        if (p - s == 2 && s[0] == '.' && s[1] == '.') return 1;
    }
    return 0;
}

static int join_rel(const char *root, const char *rel, char *out, size_t cap) {
    size_t rl = strlen(root), o = rl;
    if (rl == 0 || rl + 2 > cap) return -1;
    memcpy(out, root, rl);
    if (out[o - 1] != '/') out[o++] = '/';
    int wrote = 0;
    for (const char *p = rel; *p;) {
        while (*p == '/') p++;
        const char *s = p;
        while (*p && *p != '/') p++;
        size_t l = (size_t)(p - s);
        if (l == 0 || (l == 1 && s[0] == '.')) continue;
        if (wrote) {
            if (o + 1 >= cap) return -1;
            out[o++] = '/';
        }
        if (o + l + 1 > cap) return -1;
        memcpy(out + o, s, l);
        o += l;
        wrote = 1;
    }
    size_t rn = strlen(rel);
    if (wrote && rn && rel[rn - 1] == '/' && o + 1 < cap) out[o++] = '/';
    out[o] = '\0';
    return 0;
}

/* Build root/rel and create its parent directories.  Every component below
 * root is checked with lstat(), so an archive cannot escape through a symlink
 * planted by an earlier entry. */
static int prepare(const char *root, const char *rel, char *full, size_t cap) {
    if (!root || !rel || name_unsafe(rel)) return -2;
    size_t rl = strlen(root);
    while (rl > 1 && root[rl - 1] == '/') rl--;
    if (join_rel(root, rel, full, cap) != 0) return -1;
    char tmp[PATH_MAX_LOCAL];
    if (strlen(full) >= sizeof(tmp)) return -1;
    strcpy(tmp, full);
    size_t start = rl;
    if (root[rl - 1] != '/') start++;
    for (char *p = tmp + start; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        struct stat st;
        if (lstat(tmp, &st) == 0) {
            if (!S_ISDIR(st.st_mode)) return -1;
        } else if (errno != ENOENT || mkdir(tmp, 0700) != 0) {
            return -1;
        }
        *p = '/';
    }
    return 0;
}

int archive_fs_write(const char *root, const char *rel, const void *data,
                     size_t size, int overwrite) {
    char full[PATH_MAX_LOCAL];
    int r = prepare(root, rel, full, sizeof(full));
    if (r != 0) return r;
    if (overwrite) {
        struct stat st;
        if (lstat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode) || unlink(full) != 0) return -1;
        }
    }
    int fd = open(full, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    int ok = fchmod(fd, 0600) == 0 && write_all(fd, data, size) == 0;
    if (close(fd) != 0) ok = 0;
    if (!ok) unlink(full);
    return ok ? 0 : -1;
}

int archive_fs_mkdir(const char *root, const char *rel) {
    char clean[PATH_MAX_LOCAL], full[PATH_MAX_LOCAL];
    if (!rel || name_unsafe(rel) || strlen(rel) >= sizeof(clean)) {
        return !rel || name_unsafe(rel) ? -2 : -1;
    }
    strcpy(clean, rel);
    size_t n = strlen(clean);
    while (n > 1 && clean[n - 1] == '/') clean[--n] = '\0';
    if (prepare(root, clean, full, sizeof(full)) != 0) return -1;
    struct stat st;
    if (lstat(full, &st) == 0) return S_ISDIR(st.st_mode) ? 0 : -1;
    if (errno != ENOENT || mkdir(full, 0700) != 0) return -1;
    return chmod(full, 0700) == 0 ? 0 : -1;
}

int archive_fs_symlink(const char *root, const char *rel, const char *target,
                       int overwrite) {
    char full[PATH_MAX_LOCAL];
    if (name_unsafe(rel) || link_unsafe(target)) return -2;
    int r = prepare(root, rel, full, sizeof(full));
    if (r != 0) return r;
    struct stat st;
    int exists = lstat(full, &st) == 0;
    if (exists) {
        if (!overwrite || S_ISDIR(st.st_mode) || unlink(full) != 0) return -1;
    }
    return symlink(target, full) == 0 ? 0 : -1;
}
