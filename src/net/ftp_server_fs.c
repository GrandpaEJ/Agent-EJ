#define _XOPEN_SOURCE 700
#define FTP_SERVER_BUILD
#include "ftp_server.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void clean_name(char *dst, size_t cap, const char *src)
{
    size_t i;
    for (i = 0; src[i] && i + 1 < cap; i++) {
        unsigned char ch = (unsigned char)src[i];
        dst[i] = (ch < 0x20 || ch == 0x7f) ? '?' : (char)ch;
    }
    dst[i] = '\0';
}

static int under_root(const char *root, const char *path)
{
    size_t n = strlen(root);
    if (strncmp(root, path, n) != 0) return 0;
    if (path[n] == '\0') return 1;
    return root[n - 1] == '/' || path[n] == '/';
}
int ftp_vpath(const char *cwd, const char *arg, char *out, size_t cap)
{
    char raw[PATH_MAX * 2];
    const char *p;
    size_t o = 0;
    int n;
    if (arg[0] == '/') n = snprintf(raw, sizeof raw, "%s", arg);
    else n = snprintf(raw, sizeof raw, "%s/%s", cwd, arg);
    if (n < 0 || (size_t)n >= sizeof raw) return -1;
    p = raw;
    while (*p) {
        const char *q;
        size_t len;
        while (*p == '/') p++;
        q = p;
        while (*q && *q != '/') q++;
        len = (size_t)(q - p);
        if (len == 0) break;
        if (len == 2 && p[0] == '.' && p[1] == '.') return -1;
        if (!(len == 1 && p[0] == '.')) {
            if (o + len + 2 > cap) return -1;
            out[o++] = '/';
            memcpy(out + o, p, len);
            o += len;
        }
        p = q;
    }
    if (o == 0) {
        if (cap < 2) return -1;
        out[o++] = '/';
    }
    out[o] = '\0';
    return 0;
}
int ftp_resolve(const char *root, const char *cwd, const char *arg,
                int missing, char *out, size_t cap)
{
    char vp[PATH_MAX], full[PATH_MAX * 2], real[PATH_MAX];
    char parent[PATH_MAX], preal[PATH_MAX];
    const char *slash, *name;
    size_t plen;
    int n;
    if (ftp_vpath(cwd, arg, vp, sizeof vp) != 0) return -1;
    if (strcmp(vp, "/") == 0) n = snprintf(full, sizeof full, "%s", root);
    else n = snprintf(full, sizeof full, "%s%s", root, vp);
    if (n < 0 || (size_t)n >= sizeof full) return -1;
    if (realpath(full, real)) {
        if (!under_root(root, real)) return -1;
        if (strlen(real) + 1 > cap) return -1;
        strcpy(out, real);
        return 0;
    }
    if (!missing) return -1;
    slash = strrchr(vp, '/');
    if (!slash) return -1;
    name = slash + 1;
    if (*name == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -1;
    plen = (size_t)(slash - vp);
    if (plen == 0) strcpy(parent, "/");
    else {
        memcpy(parent, vp, plen);
        parent[plen] = '\0';
    }
    if (ftp_resolve(root, "/", parent, 0, preal, sizeof preal) != 0)
        return -1;
    n = snprintf(out, cap, "%s%s%s", preal,
                 strcmp(preal, "/") == 0 ? "" : "/", name);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}
static int list_one(int fd, const char *name, const struct stat *st, int names_only)
{
    char clean[NAME_MAX + 1], line[PATH_MAX + 128], date[32], perms[11];
    struct tm tm;
    mode_t m = st->st_mode;
    int n;
    clean_name(clean, sizeof clean, name);
    if (names_only) {
        n = snprintf(line, sizeof line, "%s\r\n", clean);
        return (n < 0 || (size_t)n >= sizeof line) ? -1 : ftp_send_all(fd, line, (size_t)n);
    }
    perms[0] = S_ISDIR(m) ? 'd' : '-';
    perms[1] = (m & S_IRUSR) ? 'r' : '-';
    perms[2] = (m & S_IWUSR) ? 'w' : '-';
    perms[3] = (m & S_IXUSR) ? 'x' : '-';
    perms[4] = (m & S_IRGRP) ? 'r' : '-';
    perms[5] = (m & S_IWGRP) ? 'w' : '-';
    perms[6] = (m & S_IXGRP) ? 'x' : '-';
    perms[7] = (m & S_IROTH) ? 'r' : '-';
    perms[8] = (m & S_IWOTH) ? 'w' : '-';
    perms[9] = (m & S_IXOTH) ? 'x' : '-';
    perms[10] = '\0';
    if (!localtime_r(&st->st_mtime, &tm) ||
        !strftime(date, sizeof date, "%b %e %H:%M", &tm))
        strcpy(date, "Jan  1 00:00");
    n = snprintf(line, sizeof line, "%s 1 ftp ftp %lld %s %s\r\n", perms,
                 (long long)st->st_size, date, clean);
    return (n < 0 || (size_t)n >= sizeof line) ? -1 : ftp_send_all(fd, line, (size_t)n);
}
int ftp_send_listing(int dfd, const char *path, int names_only)
{
    struct stat st;
    DIR *dir;
    struct dirent *ent;
    const char *base;
    int rc = 0;
    if (stat(path, &st) != 0) return -1;
    if (!S_ISDIR(st.st_mode)) {
        base = strrchr(path, '/');
        return list_one(dfd, base ? base + 1 : path, &st, names_only);
    }
    dir = opendir(path);
    if (!dir) return -1;
    while ((ent = readdir(dir)) != NULL) {
        char full[PATH_MAX * 2];
        struct stat es;
        int n;
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        n = snprintf(full, sizeof full, "%s/%s", path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof full) continue;
        if (lstat(full, &es) != 0) continue;
        if (list_one(dfd, ent->d_name, &es, names_only) != 0) {
            rc = -1;
            break;
        }
    }
    closedir(dir);
    return rc;
}
int ftp_send_file(int dfd, int ffd, volatile int *stop)
{
    char buf[8192];
    ssize_t n;
    while ((n = read(ffd, buf, sizeof buf)) > 0) {
        if (stop && *stop) return -1;
        if (ftp_send_all(dfd, buf, (size_t)n) != 0) return -1;
    }
    return n < 0 ? -1 : 0;
}
void ftp_cmd_cwd(ftp_srv *s, ftp_client *c, const char *arg)
{
    char vp[PATH_MAX], real[PATH_MAX];
    struct stat st;
    if (ftp_vpath(c->cwd, arg, vp, sizeof vp) != 0 ||
        ftp_resolve(s->root, c->cwd, arg, 0, real, sizeof real) != 0 ||
        stat(real, &st) != 0 || !S_ISDIR(st.st_mode)) {
        ftp_reply(c->fd, "550 Directory unavailable\r\n");
        return;
    }
    strcpy(c->cwd, vp);
    ftp_reply(c->fd, "250 Directory changed\r\n");
}
void ftp_cmd_cdup(ftp_client *c)
{
    char *slash = strrchr(c->cwd, '/');
    if (!slash || slash == c->cwd) { c->cwd[0] = '/'; c->cwd[1] = '\0'; }
    else *slash = '\0';
    ftp_reply(c->fd, "250 Directory changed\r\n");
}
void ftp_cmd_dele(ftp_srv *s, ftp_client *c, const char *arg)
{
    char real[PATH_MAX];
    struct stat st;
    if (s->cfg->read_only) ftp_reply(c->fd, "550 Read-only server\r\n");
    else if (ftp_resolve(s->root, c->cwd, arg, 0, real, sizeof real) == 0 &&
             stat(real, &st) == 0 && !S_ISDIR(st.st_mode) && unlink(real) == 0)
        ftp_reply(c->fd, "250 Deleted\r\n");
    else
        ftp_reply(c->fd, "550 Delete failed\r\n");
}
void ftp_cmd_rnfr(ftp_srv *s, ftp_client *c, const char *arg)
{
    char real[PATH_MAX];
    if (s->cfg->read_only) {
        ftp_reply(c->fd, "550 Read-only server\r\n");
    } else if (ftp_resolve(s->root, c->cwd, arg, 0, real, sizeof real) == 0) {
        strcpy(c->rnfr, real);
        ftp_reply(c->fd, "350 Ready for destination\r\n");
    } else {
        ftp_reply(c->fd, "550 File unavailable\r\n");
    }
}
void ftp_cmd_rnto(ftp_srv *s, ftp_client *c, const char *arg)
{
    char dest[PATH_MAX];
    if (s->cfg->read_only) {
        ftp_reply(c->fd, "550 Read-only server\r\n");
    } else if (c->rnfr[0] == '\0') {
        ftp_reply(c->fd, "503 RNFR required\r\n");
    } else if (ftp_resolve(s->root, c->cwd, arg, 1, dest, sizeof dest) == 0 &&
               rename(c->rnfr, dest) == 0) {
        c->rnfr[0] = '\0';
        ftp_reply(c->fd, "250 Renamed\r\n");
    } else {
        ftp_reply(c->fd, "550 Rename failed\r\n");
    }
}
void ftp_cmd_mkd(ftp_srv *s, ftp_client *c, const char *arg)
{
    char real[PATH_MAX];
    if (s->cfg->read_only) {
        ftp_reply(c->fd, "550 Read-only server\r\n");
    } else if (ftp_resolve(s->root, c->cwd, arg, 1, real, sizeof real) == 0 &&
               mkdir(real, 0755) == 0) {
        ftp_reply(c->fd, "257 Directory created\r\n");
    } else {
        ftp_reply(c->fd, "550 Create failed\r\n");
    }
}
void ftp_cmd_rmd(ftp_srv *s, ftp_client *c, const char *arg)
{
    char real[PATH_MAX];
    if (s->cfg->read_only) {
        ftp_reply(c->fd, "550 Read-only server\r\n");
    } else if (ftp_resolve(s->root, c->cwd, arg, 0, real, sizeof real) == 0 &&
               strcmp(real, s->root) != 0 && rmdir(real) == 0) {
        ftp_reply(c->fd, "250 Removed\r\n");
    } else {
        ftp_reply(c->fd, "550 Remove failed\r\n");
    }
}
