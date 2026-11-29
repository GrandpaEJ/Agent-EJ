#define _POSIX_C_SOURCE 200809L
#define FTP_CLIENT_BUILD
#include "ftp_client.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int expect_code(ftp_client *c, int code, int lo, int hi,
                       const char *what)
{
    if (code >= lo && code <= hi) return 0;
    if (code >= 0) ftp_c_error(c, "%s failed (%d): %.200s", what, code, c->msg);
    return -1;
}

static int one_arg(ftp_client *c, const char *verb, const char *arg,
                   int lo, int hi, const char *what)
{
    if (!c || !ftp_c_arg_ok(arg)) {
        ftp_c_error(c, "invalid %s argument", what);
        return -1;
    }
    return expect_code(c, ftp_c_cmd(c, "%s %s", verb, arg), lo, hi, what);
}

int ftp_pwd(ftp_client *c, char *out, size_t cap)
{
    const char *p;
    size_t o = 0;
    if (!c || !out || cap == 0) return -1;
    out[0] = '\0';
    if (expect_code(c, ftp_c_cmd(c, "PWD"), 257, 257, "PWD") != 0)
        return -1;
    p = strchr(c->msg, '"');
    if (!p) { ftp_c_error(c, "PWD reply has no quoted path"); return -1; }
    for (p++; *p; p++) {
        if (*p == '"') {
            if (p[1] != '"') { out[o] = '\0'; return 0; }
            p++;
        }
        if (o + 1 >= cap) {
            ftp_c_error(c, "PWD path does not fit in %zu bytes", cap);
            return -1;
        }
        out[o++] = (unsigned char)*p < 0x20 || (unsigned char)*p == 0x7f
                       ? '?' : *p;
    }
    ftp_c_error(c, "PWD reply has an unterminated path");
    return -1;
}

int ftp_cwd(ftp_client *c, const char *dir)
{
    return one_arg(c, "CWD", dir, 200, 299, "CWD");
}

int ftp_delete(ftp_client *c, const char *remote)
{
    return one_arg(c, "DELE", remote, 200, 299, "DELE");
}

int ftp_mkdir(ftp_client *c, const char *dir)
{
    return one_arg(c, "MKD", dir, 200, 299, "MKD");
}

int ftp_rename(ftp_client *c, const char *from, const char *to)
{
    if (one_arg(c, "RNFR", from, 300, 399, "RNFR") != 0) return -1;
    return one_arg(c, "RNTO", to, 200, 299, "RNTO");
}

typedef struct {
    char **v;
    int n, cap;
} entries;

static void free_entries(entries *e)
{
    int i;
    for (i = 0; i < e->n; i++) free(e->v[i]);
    free(e->v);
    e->v = NULL;
    e->n = 0;
    e->cap = 0;
}

static int add_entry(entries *e, const char *name, long long size, char kind)
{
    char clean[FTPC_LINE_MAX];
    char line[FTPC_LINE_MAX + 64];
    char *dup;
    size_t i;
    if (e->n >= FTPC_LIST_MAX) return -1;
    if (e->n == e->cap) {
        int nc = e->cap ? e->cap * 2 : 16;
        char **nv;
        if (nc > FTPC_LIST_MAX) nc = FTPC_LIST_MAX;
        nv = realloc(e->v, (size_t)nc * sizeof *nv);
        if (!nv) return -1;
        e->v = nv;
        e->cap = nc;
    }
    for (i = 0; name[i] && i + 1 < sizeof clean; i++) {
        unsigned char ch = (unsigned char)name[i];
        clean[i] = (ch < 0x20 || ch == 0x7f || ch == '\t') ? '?' : (char)ch;
    }
    clean[i] = '\0';
    snprintf(line, sizeof line, "%s\t%lld\t%c", clean, size, kind);
    dup = strdup(line);
    if (!dup) return -1;
    e->v[e->n++] = dup;
    return 0;
}

/* UNIX "ls -l" style listing: perms links owner group size month day time name */
static void parse_list_line(const char *line, char *name, size_t cap,
                            long long *size, char *kind)
{
    char tmp[FTPC_LINE_MAX];
    char *p, *tok[8];
    int i;
    while (*line == ' ' || *line == '\t') line++;
    name[0] = '\0';
    if (strncmp(line, "total ", 6) == 0) return;
    snprintf(tmp, sizeof tmp, "%s", line);
    p = tmp;
    for (i = 0; i < 8; i++) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        tok[i] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    if (i == 8) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p) {
            char *arrow;
            *size = strtoll(tok[4], NULL, 10);
            *kind = tok[0][0] == 'd' ? 'd' : tok[0][0] == 'l' ? 'l' : 'f';
            snprintf(name, cap, "%s", p);
            arrow = *kind == 'l' ? strstr(name, " -> ") : NULL;
            if (arrow) *arrow = '\0';
            return;
        }
        return;
    }
    *size = -1;
    *kind = 'f';
    snprintf(name, cap, "%s", line);
}

static int add_line(entries *e, char *line, size_t len, int names_only)
{
    char name[FTPC_LINE_MAX];
    long long size = -1;
    char kind = 'f';
    if (len && line[len - 1] == '\r') len--;
    line[len] = '\0';
    if (!len) return 0;
    if (names_only) {
        snprintf(name, sizeof name, "%s", line);
        size = -1;
        kind = 'f';
    } else {
        parse_list_line(line, name, sizeof name, &size, &kind);
    }
    if (!name[0]) return 0;
    return add_entry(e, name, size, kind);
}

static int list_try(ftp_client *c, const char *dir, int names_only,
                    char ***out, int *count)
{
    entries e = {0};
    char line[FTPC_LINE_MAX];
    char *buf = NULL;
    size_t ll = 0;
    unsigned long long total = 0;
    int code, dfd = -1, rc = -1;
    ssize_t n;
    *out = NULL; *count = 0;
    if (ftp_c_passive(c) != 0) return -1;
    dfd = ftp_c_connect(c->data_ip, c->pasv_port);
    if (dfd < 0) {
        ftp_c_error(c, "cannot open data connection: %s", strerror(errno));
        return -1;
    }
    if (dir && *dir)
        code = ftp_c_cmd(c, "%s %s", names_only ? "NLST" : "LIST", dir);
    else
        code = ftp_c_cmd(c, "%s", names_only ? "NLST" : "LIST");
    if (code < 0) goto out;
    if (code >= 400) {
        ftp_c_error(c, "%s refused (%d): %.200s",
                    names_only ? "NLST" : "LIST", code, c->msg);
        rc = 1;
        goto out;
    }
    if (code < 100 || code >= 200) {
        ftp_c_error(c, "unexpected %s reply (%d)",
                    names_only ? "NLST" : "LIST", code);
        goto out;
    }
    buf = malloc(FTPC_IO_BUF);
    if (!buf) { ftp_c_error(c, "out of memory"); goto out; }
    while ((n = read(dfd, buf, FTPC_IO_BUF)) != 0) {
        ssize_t i;
        if (n < 0) {
            if (errno == EINTR) continue;
            ftp_c_error(c, "data read failed: %s", strerror(errno));
            goto out;
        }
        total += (unsigned long long)n;
        if (total > FTPC_LIST_BYTES) {
            ftp_c_error(c, "listing exceeds %llu bytes", FTPC_LIST_BYTES);
            goto out;
        }
        for (i = 0; i < n; i++) {
            unsigned char ch = (unsigned char)buf[i];
            if (ch == '\n') {
                if (add_line(&e, line, ll, names_only) != 0) {
                    ftp_c_error(c, "listing too large");
                    goto out;
                }
                ll = 0;
            } else if (ll + 1 < sizeof line) {
                line[ll++] = ch == '\0' ? '?' : (char)ch;
            } else {
                ftp_c_error(c, "listing line is too long");
                goto out;
            }
        }
    }
    if (ll && add_line(&e, line, ll, names_only) != 0) {
        ftp_c_error(c, "listing too large");
        goto out;
    }
    close(dfd);
    dfd = -1;
    code = ftp_c_read_reply(c);
    if (code < 200 || code >= 300) {
        if (code >= 0)
            ftp_c_error(c, "listing incomplete (%d): %.200s", code, c->msg);
        goto out;
    }
    *out = e.v;
    *count = e.n;
    e.v = NULL;
    e.n = 0;
    rc = 0;
out:
    if (dfd >= 0) close(dfd);
    free(buf);
    free_entries(&e);
    return rc;
}

int ftp_list(ftp_client *c, const char *dir, char ***names, int *count)
{
    int r;
    if (!c || !names || !count) return -1;
    *names = NULL; *count = 0;
    if (dir && *dir && !ftp_c_arg_ok(dir)) {
        ftp_c_error(c, "invalid directory argument"); return -1;
    }
    r = list_try(c, dir, 0, names, count);
    if (r == 1) r = list_try(c, dir, 1, names, count);
    return r == 0 ? 0 : -1;
}
