#define _POSIX_C_SOURCE 200809L
#define FTP_CLIENT_BUILD
#include "ftp_client.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#define FTPC_PATH_MAX 4096

static int epsv_port(const char *msg, int *port)
{
    const char *p = strchr(msg, '(');
    char d, *end;
    unsigned long v;
    if (!p || !p[1]) return -1;
    d = p[1];
    p += 2;
    if (p[0] != d || p[1] != d) return -1;
    p += 2;
    v = strtoul(p, &end, 10);
    if (end == p || *end != d || end[1] != ')' || v < 1 || v > 65535) return -1;
    *port = (int)v;
    return 0;
}

static int pasv_addr(const char *msg, unsigned v[6])
{
    const char *p = strchr(msg, '(');
    int i;
    if (p) {
        if (sscanf(p, "(%u,%u,%u,%u,%u,%u)", &v[0], &v[1], &v[2],
                   &v[3], &v[4], &v[5]) == 6)
            return 0;
    }
    if (sscanf(msg, "%u,%u,%u,%u,%u,%u", &v[0], &v[1], &v[2],
               &v[3], &v[4], &v[5]) == 6)
        return 0;
    for (i = 0; i < 6; i++) v[i] = 0;
    return -1;
}

int ftp_c_passive(ftp_client *c)
{
    unsigned v[6];
    int code, port = 0;
    if (!c) return -1;
    code = ftp_c_cmd(c, "EPSV");
    if (code == 229 && epsv_port(c->msg, &port) == 0) {
        snprintf(c->data_ip, sizeof c->data_ip, "%s", c->host);
        c->pasv_port = port;
        return 0;
    }
    code = ftp_c_cmd(c, "PASV");
    if (code != 227) {
        if (code >= 0)
            ftp_c_error(c, "passive mode refused (%d): %.200s", code, c->msg);
        return -1;
    }
    if (pasv_addr(c->msg, v) != 0) {
        ftp_c_error(c, "cannot parse PASV reply");
        return -1;
    }
    if (v[0] > 255 || v[1] > 255 || v[2] > 255 || v[3] > 255 ||
        v[4] > 255 || v[5] > 255) {
        ftp_c_error(c, "bad PASV address");
        return -1;
    }
    port = (int)(v[4] * 256 + v[5]);
    if (port < 1 || port > 65535) {
        ftp_c_error(c, "bad PASV port");
        return -1;
    }
    if (v[0] == 0 && v[1] == 0 && v[2] == 0 && v[3] == 0)
        snprintf(c->data_ip, sizeof c->data_ip, "%s", c->host);
    else
        snprintf(c->data_ip, sizeof c->data_ip, "%u.%u.%u.%u",
                 v[0], v[1], v[2], v[3]);
    c->pasv_port = port;
    return 0;
}

static int put_all(int fd, const char *p, size_t len, int sock)
{
    while (len) {
        ssize_t n = sock ? send(fd, p, len, MSG_NOSIGNAL)
                         : write(fd, p, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int open_data(ftp_client *c)
{
    int fd;
    if (ftp_c_passive(c) != 0) return -1;
    fd = ftp_c_connect(c->data_ip, c->pasv_port);
    if (fd < 0)
        ftp_c_error(c, "cannot open data connection to %s:%d: %s",
                    c->data_ip, c->pasv_port, strerror(errno));
    return fd;
}

static int preliminary(ftp_client *c, const char *what, int code)
{
    if (code < 0) return -1;
    if (code >= 100 && code < 200) return 0;
    ftp_c_error(c, "%s refused (%d): %.200s", what, code, c->msg);
    return -1;
}

static int completion(ftp_client *c, const char *what)
{
    int code = ftp_c_read_reply(c);
    if (code >= 200 && code < 300) return 0;
    if (code >= 0)
        ftp_c_error(c, "%s incomplete (%d): %.200s", what, code, c->msg);
    return -1;
}

int ftp_download(ftp_client *c, const char *remote, const char *local)
{
    char tmp[FTPC_PATH_MAX], *buf = NULL;
    int tfd = -1, dfd = -1, code, rc = -1, n;
    long long want = -1;
    unsigned long long got = 0;
    if (!c || !ftp_c_arg_ok(remote) || !ftp_c_arg_ok(local)) {
        ftp_c_error(c, "invalid remote or local path");
        return -1;
    }
    n = snprintf(tmp, sizeof tmp, "%s.XXXXXX", local);
    if (n < 0 || (size_t)n >= sizeof tmp) {
        ftp_c_error(c, "local path is too long");
        return -1;
    }
    tfd = mkstemp(tmp);
    if (tfd < 0) {
        ftp_c_error(c, "cannot create %s: %s", tmp, strerror(errno));
        return -1;
    }
    code = ftp_c_cmd(c, "SIZE %s", remote);
    if (code == 213) want = strtoll(c->msg, NULL, 10);
    dfd = open_data(c);
    if (dfd < 0) goto out;
    code = ftp_c_cmd(c, "RETR %s", remote);
    if (preliminary(c, "RETR", code) != 0) goto out;
    buf = malloc(FTPC_IO_BUF);
    if (!buf) {
        ftp_c_error(c, "out of memory");
        goto out;
    }
    for (;;) {
        ssize_t r = read(dfd, buf, FTPC_IO_BUF);
        if (r == 0) break;
        if (r < 0) {
            if (errno == EINTR) continue;
            ftp_c_error(c, "data read failed: %s", strerror(errno));
            goto out;
        }
        if (put_all(tfd, buf, (size_t)r, 0) != 0) {
            ftp_c_error(c, "local write failed: %s", strerror(errno));
            goto out;
        }
        got += (unsigned long long)r;
    }
    close(dfd);
    dfd = -1;
    if (completion(c, "RETR") != 0) goto out;
    if (want >= 0 && got != (unsigned long long)want) {
        ftp_c_error(c, "size mismatch: expected %lld, got %llu", want, got);
        goto out;
    }
    if (close(tfd) != 0) {
        tfd = -1;
        ftp_c_error(c, "local close failed: %s", strerror(errno));
        goto out;
    }
    tfd = -1;
    if (rename(tmp, local) != 0) {
        ftp_c_error(c, "cannot rename %s: %s", local, strerror(errno));
        goto out;
    }
    rc = 0;
out:
    if (dfd >= 0) close(dfd);
    if (tfd >= 0) close(tfd);
    if (rc != 0) unlink(tmp);
    free(buf);
    return rc;
}

int ftp_upload(ftp_client *c, const char *local, const char *remote)
{
    struct stat st;
    char *buf = NULL;
    int ffd = -1, dfd = -1, code, rc = -1;
    if (!c || !ftp_c_arg_ok(remote) || !ftp_c_arg_ok(local)) {
        ftp_c_error(c, "invalid remote or local path");
        return -1;
    }
    ffd = open(local, O_RDONLY);
    if (ffd < 0) {
        ftp_c_error(c, "cannot open %s: %s", local, strerror(errno));
        return -1;
    }
    if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ftp_c_error(c, "%s is not a regular file", local);
        goto out;
    }
    dfd = open_data(c);
    if (dfd < 0) goto out;
    code = ftp_c_cmd(c, "STOR %s", remote);
    if (preliminary(c, "STOR", code) != 0) goto out;
    buf = malloc(FTPC_IO_BUF);
    if (!buf) {
        ftp_c_error(c, "out of memory");
        goto out;
    }
    for (;;) {
        ssize_t r = read(ffd, buf, FTPC_IO_BUF);
        if (r == 0) break;
        if (r < 0) {
            if (errno == EINTR) continue;
            ftp_c_error(c, "local read failed: %s", strerror(errno));
            goto out;
        }
        if (put_all(dfd, buf, (size_t)r, 1) != 0) {
            ftp_c_error(c, "data send failed: %s", strerror(errno));
            goto out;
        }
    }
    (void)shutdown(dfd, SHUT_WR);
    close(dfd);
    dfd = -1;
    if (completion(c, "STOR") != 0) goto out;
    rc = 0;
out:
    if (dfd >= 0) close(dfd);
    if (ffd >= 0) close(ffd);
    free(buf);
    return rc;
}
