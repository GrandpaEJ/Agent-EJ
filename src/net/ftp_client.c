#define _POSIX_C_SOURCE 200809L
#define FTP_CLIENT_BUILD
#include "ftp_client.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

void ftp_c_error(ftp_client *c, const char *fmt, ...)
{
    va_list ap;
    if (!c) return;
    va_start(ap, fmt);
    vsnprintf(c->err, sizeof c->err, fmt, ap);
    va_end(ap);
}

int ftp_c_arg_ok(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    if (!s || !*s) return 0;
    for (; *p; p++)
        if (*p < 0x20 || *p == 0x7f) return 0;
    return 1;
}

static int send_all(int fd, const char *p, size_t len)
{
    while (len) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int read_line(ftp_client *c, char *out, size_t cap)
{
    size_t n = 0;
    if (!c || c->fd < 0) return -1;
    for (;;) {
        int ch;
        if (c->rpos >= c->rlen) {
            ssize_t r = recv(c->fd, c->rbuf, sizeof c->rbuf, 0);
            if (r > 0) {
                c->rlen = (int)r;
                c->rpos = 0;
            } else if (r == 0) {
                ftp_c_error(c, "control connection closed");
                return -1;
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                ftp_c_error(c, "control timeout (%ds)", FTPC_TIMEOUT_SEC);
                return -1;
            } else {
                ftp_c_error(c, "control read failed: %s", strerror(errno));
                return -1;
            }
        }
        ch = (unsigned char)c->rbuf[c->rpos++];
        if (ch == '\n') {
            if (n && out[n - 1] == '\r') n--;
            out[n] = '\0';
            return 0;
        }
        if (n + 1 >= cap) {
            ftp_c_error(c, "control reply line is too long");
            return -1;
        }
        out[n++] = (char)ch;
    }
}

static void store_msg(ftp_client *c, const char *line)
{
    const char *src = strlen(line) > 4 && (line[3] == ' ' || line[3] == '-')
                          ? line + 4 : "";
    size_t i = 0;
    while (src[i] && i + 1 < sizeof c->msg) {
        unsigned char ch = (unsigned char)src[i];
        c->msg[i++] = (ch < 0x20 || ch == 0x7f) ? ' ' : (char)ch;
    }
    c->msg[i] = '\0';
}

int ftp_c_read_reply(ftp_client *c)
{
    char line[FTPC_LINE_MAX], tag[4];
    int code, lines;
    if (!c || c->fd < 0) return -1;
    if (read_line(c, line, sizeof line) != 0) return -1;
    if (strlen(line) < 3 || !isdigit((unsigned char)line[0]) ||
        !isdigit((unsigned char)line[1]) || !isdigit((unsigned char)line[2])) {
        ftp_c_error(c, "malformed reply: %.80s", line);
        return -1;
    }
    memcpy(tag, line, 3);
    tag[3] = '\0';
    code = (tag[0] - '0') * 100 + (tag[1] - '0') * 10 + (tag[2] - '0');
    c->code = code;
    store_msg(c, line);
    if (line[3] != '-') return code;
    for (lines = 0; lines < 512; lines++) {
        if (read_line(c, line, sizeof line) != 0) return -1;
        if (strlen(line) >= 3 && memcmp(line, tag, 3) == 0 &&
            (line[3] == ' ' || line[3] == '\0')) {
            store_msg(c, line);
            return code;
        }
    }
    ftp_c_error(c, "multiline reply is too long");
    return -1;
}

int ftp_c_cmd(ftp_client *c, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    int n;
    if (!c || c->fd < 0) return -1;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof buf - 2, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof buf - 2) {
        ftp_c_error(c, "command too long");
        return -1;
    }
    buf[n++] = '\r';
    buf[n++] = '\n';
    if (send_all(c->fd, buf, (size_t)n) != 0) {
        ftp_c_error(c, "control write failed: %s", strerror(errno));
        return -1;
    }
    return ftp_c_read_reply(c);
}

static int connect_timeout(int fd, const struct sockaddr *sa, socklen_t len)
{
    struct pollfd p = {.fd = fd, .events = POLLOUT};
    int fl = fcntl(fd, F_GETFL, 0), err = 0, r;
    socklen_t el = sizeof err;
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0) return -1;
    if (connect(fd, sa, len) != 0) {
        if (errno != EINPROGRESS) goto bad;
        do r = poll(&p, 1, FTPC_TIMEOUT_SEC * 1000);
        while (r < 0 && errno == EINTR);
        if (r <= 0) { errno = ETIMEDOUT; goto bad; }
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) {
            errno = err ? err : ECONNREFUSED;
            goto bad;
        }
    }
    if (fcntl(fd, F_SETFL, fl) == 0) return 0;
bad:
    (void)fcntl(fd, F_SETFL, fl);
    return -1;
}

int ftp_c_connect(const char *host, int port)
{
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
    struct addrinfo *res = NULL, *rp;
    struct timeval tv = {FTPC_TIMEOUT_SEC, 0};
    char service[16];
    int fd = -1;
    if (!host || port < 1 || port > 65535) return -1;
    snprintf(service, sizeof service, "%d", port);
    if (getaddrinfo(host, service, &hints, &res) != 0) {
        errno = EHOSTUNREACH;
        return -1;
    }
    for (rp = res; rp; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd >= 0 && connect_timeout(fd, rp->ai_addr, rp->ai_addrlen) == 0)
            break;
        if (fd >= 0) close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return -1;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    return fd;
}

static void fail_reply(ftp_client *c, const char *what, int code)
{
    if (code >= 0)
        ftp_c_error(c, "%s failed (%d): %.200s", what, code, c->msg);
}

ftp_client *ftp_connect(const char *host, int port, const char *user,
                        const char *pass, char *err, size_t errcap)
{
    ftp_client *c;
    const char *u = user && *user ? user : "anonymous";
    const char *p = pass ? pass : "anonymous@";
    int code;
    if (err && errcap) err[0] = '\0';
    if (!ftp_c_arg_ok(host) || strlen(host) > 255 ||
        port < 1 || port > 65535 ||
        (user && *user && !ftp_c_arg_ok(user)) ||
        (pass && *pass && !ftp_c_arg_ok(pass))) {
        if (err && errcap) snprintf(err, errcap, "invalid host or credentials");
        return NULL;
    }
    c = calloc(1, sizeof *c);
    if (!c) {
        if (err && errcap) snprintf(err, errcap, "out of memory");
        return NULL;
    }
    c->fd = -1; c->pasv_port = -1;
    snprintf(c->host, sizeof c->host, "%s", host);    c->fd = ftp_c_connect(host, port);
    if (c->fd < 0) {
        ftp_c_error(c, "cannot connect to %s:%d: %s", host, port,
                    strerror(errno));
        goto fail;
    }
    code = ftp_c_read_reply(c);
    if (code != 220) { fail_reply(c, "greeting", code); goto fail; }
    code = ftp_c_cmd(c, "USER %s", u);
    if (code == 331) code = ftp_c_cmd(c, "PASS %s", p);
    if (code != 230 && code != 202) { fail_reply(c, "login", code); goto fail; }
    code = ftp_c_cmd(c, "TYPE I");
    if (code < 200 || code >= 300) { fail_reply(c, "TYPE I", code); goto fail; }
    return c;
fail:
    if (err && errcap) snprintf(err, errcap, "%s", c->err);
    ftp_close(c);
    return NULL;
}

void ftp_close(ftp_client *c)
{
    if (!c) return;
    if (c->fd >= 0) {
        (void)send_all(c->fd, "QUIT\r\n", 6);
        close(c->fd);
    }
    free(c);
}

const char *ftp_error(const ftp_client *c)
{
    return c ? c->err : "invalid client";
}
