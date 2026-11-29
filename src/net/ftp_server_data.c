#define FTP_SERVER_BUILD
#include "ftp_server.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int pasv_open(ftp_client *c)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    int fam, fd, n;
    if (c->pasv_fd >= 0) {
        close(c->pasv_fd);
        c->pasv_fd = -1;
    }
    if (getsockname(c->fd, (struct sockaddr *)&ss, &sl) != 0) return -1;
    fam = ss.ss_family;
    fd = socket(fam, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (fam == AF_INET6) {
        struct sockaddr_in6 a;
        int off = 0;
        (void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off);
        memset(&a, 0, sizeof a);
        a.sin6_family = AF_INET6;
        a.sin6_addr = in6addr_any;
        a.sin6_port = 0;
        n = bind(fd, (struct sockaddr *)&a, sizeof a);
    } else {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = 0;
        n = bind(fd, (struct sockaddr *)&a, sizeof a);
    }
    if (n != 0 || listen(fd, 1) != 0) {
        close(fd);
        return -1;
    }
    c->active_len = 0;
    c->pasv_fd = fd;
    return 0;
}

int ftp_data_open(ftp_srv *s, ftp_client *c)
{
    int fd = -1;
    if (c->pasv_fd >= 0) {
        long long end = ftp_now_ms() + FTP_DATA_WAIT * 1000LL;
        while (ftp_now_ms() < end) {
            if (s->cfg->stop && *s->cfg->stop) break;
            if (ftp_io_wait(c->pasv_fd, POLLIN, 200) > 0) {
                do {
                    fd = accept(c->pasv_fd, NULL, NULL);
                } while (fd < 0 && errno == EINTR);
                break;
            }
        }
        close(c->pasv_fd);
        c->pasv_fd = -1;
    } else if (c->active_len) {
        int fl;
        fd = socket(c->active.ss_family, SOCK_STREAM, 0);
        if (fd >= 0) {
            fl = fcntl(fd, F_GETFL, 0);
            if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0) {
                close(fd);
                fd = -1;
            } else if (connect(fd, (struct sockaddr *)&c->active,
                               c->active_len) == 0 ||
                       (errno == EINPROGRESS &&
                        ftp_io_wait(fd, POLLOUT, 5000) > 0)) {
                int err = 0;
                socklen_t el = sizeof err;
                (void)getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
                if (err != 0) {
                    close(fd);
                    fd = -1;
                }
            } else {
                close(fd);
                fd = -1;
            }
            if (fd >= 0 && fl >= 0) (void)fcntl(fd, F_SETFL, fl);
        }
        c->active_len = 0;
    }
    if (fd >= 0) {
        struct timeval tv;
        tv.tv_sec = FTP_IO_WAIT;
        tv.tv_usec = 0;
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    } else {
        ftp_reply(c->fd, "425 Cannot open data connection\r\n");
    }
    return fd;
}

void ftp_cmd_pasv(ftp_client *c, int epsv)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    unsigned char a[4];
    int port;
    if (pasv_open(c) != 0) {
        ftp_reply(c->fd, "425 Cannot open passive socket\r\n");
        return;
    }
    port = ftp_socket_port(c->pasv_fd);
    if (port < 0) {
        close(c->pasv_fd);
        c->pasv_fd = -1;
        ftp_reply(c->fd, "425 Cannot open passive socket\r\n");
        return;
    }
    if (epsv) {
        ftp_reply(c->fd, "229 Entering Extended Passive Mode (|||%d|)\r\n", port);
        return;
    }
    if (getsockname(c->fd, (struct sockaddr *)&ss, &sl) != 0) {
        ftp_reply(c->fd, "425 Cannot determine address\r\n");
        return;
    }
    if (ss.ss_family == AF_INET) {
        memcpy(a, &((struct sockaddr_in *)&ss)->sin_addr, 4);
    } else if (ss.ss_family == AF_INET6 &&
               IN6_IS_ADDR_V4MAPPED(&((struct sockaddr_in6 *)&ss)->sin6_addr)) {
        memcpy(a, ((struct sockaddr_in6 *)&ss)->sin6_addr.s6_addr + 12, 4);
    } else {
        close(c->pasv_fd);
        c->pasv_fd = -1;
        ftp_reply(c->fd, "522 Use EPSV for IPv6\r\n");
        return;
    }
    ftp_reply(c->fd, "227 Entering Passive Mode (%u,%u,%u,%u,%d,%d)\r\n",
              a[0], a[1], a[2], a[3], port / 256, port % 256);
}

void ftp_cmd_list(ftp_srv *s, ftp_client *c, const char *arg, int names_only)
{
    char real[PATH_MAX];
    int dfd;
    while (arg[0] == '-') {
        const char *sp = strchr(arg, ' ');
        if (!sp) {
            arg = "";
            break;
        }
        arg = sp + 1;
        while (*arg == ' ') arg++;
    }
    if (ftp_resolve(s->root, c->cwd, arg, 0, real, sizeof real) != 0) {
        ftp_reply(c->fd, "550 Path unavailable\r\n");
        return;
    }
    dfd = ftp_data_open(s, c);
    if (dfd < 0) return;
    ftp_reply(c->fd, "150 Opening data connection\r\n");
    if (ftp_send_listing(dfd, real, names_only) != 0) {
        close(dfd);
        ftp_reply(c->fd, "426 Transfer aborted\r\n");
        return;
    }
    close(dfd);
    ftp_reply(c->fd, "226 Transfer complete\r\n");
}

void ftp_cmd_retr(ftp_srv *s, ftp_client *c, const char *arg)
{
    char real[PATH_MAX];
    struct stat st;
    int ffd, dfd;
    if (ftp_resolve(s->root, c->cwd, arg, 0, real, sizeof real) != 0 ||
        stat(real, &st) != 0 || !S_ISREG(st.st_mode)) {
        ftp_reply(c->fd, "550 File unavailable\r\n");
        return;
    }
    ffd = open(real, O_RDONLY);
    if (ffd < 0) {
        ftp_reply(c->fd, "550 File unavailable\r\n");
        return;
    }
    dfd = ftp_data_open(s, c);
    if (dfd < 0) {
        close(ffd);
        return;
    }
    ftp_reply(c->fd, "150 Opening data connection\r\n");
    if (ftp_send_file(dfd, ffd, s->cfg->stop) != 0) {
        close(dfd);
        close(ffd);
        ftp_reply(c->fd, "426 Transfer aborted\r\n");
        return;
    }
    close(dfd);
    close(ffd);
    ftp_reply(c->fd, "226 Transfer complete\r\n");
}

void ftp_cmd_stor(ftp_srv *s, ftp_client *c, const char *arg)
{
    char real[PATH_MAX], buf[8192];
    int ffd, dfd, ok = 1;
    ssize_t n;
    if (s->cfg->read_only) {
        ftp_reply(c->fd, "550 Read-only server\r\n");
        return;
    }
    if (ftp_resolve(s->root, c->cwd, arg, 1, real, sizeof real) != 0) {
        ftp_reply(c->fd, "550 Path unavailable\r\n");
        return;
    }
    dfd = ftp_data_open(s, c);
    if (dfd < 0) return;
    ffd = open(real, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (ffd < 0) {
        close(dfd);
        ftp_reply(c->fd, "550 Cannot create file\r\n");
        return;
    }
    ftp_reply(c->fd, "150 Opening data connection\r\n");
    while ((n = read(dfd, buf, sizeof buf)) > 0) {
        if (ftp_write_all(ffd, buf, (size_t)n) != 0) {
            ok = 0;
            break;
        }
    }
    if (n < 0) ok = 0;
    close(ffd);
    close(dfd);
    ftp_reply(c->fd, "%s", ok ? "226 Transfer complete\r\n"
                               : "426 Transfer aborted\r\n");
}
