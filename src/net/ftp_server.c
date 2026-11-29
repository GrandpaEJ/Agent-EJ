#define _XOPEN_SOURCE 700
#define FTP_SERVER_BUILD
#include "ftp_server.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

long long ftp_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int ftp_io_wait(int fd, short ev, int ms)
{
    struct pollfd p;
    int r;
    p.fd = fd;
    p.events = ev;
    p.revents = 0;
    do {
        r = poll(&p, 1, ms);
    } while (r < 0 && errno == EINTR);
    if (r <= 0) return r;
    return (p.revents & (ev | POLLERR | POLLHUP)) ? 1 : 0;
}

int ftp_send_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    long long end = ftp_now_ms() + FTP_IO_WAIT * 1000LL;
    while (len) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n > 0) {
            p += n;
            len -= (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            long long left = end - ftp_now_ms();
            if (left <= 0) return -1;
            (void)ftp_io_wait(fd, POLLOUT, left < 500 ? (int)left : 500);
        } else {
            return -1;
        }
    }
    return 0;
}

int ftp_write_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len) {
        ssize_t n = write(fd, p, len);
        if (n > 0) {
            p += n;
            len -= (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return -1;
        }
    }
    return 0;
}

void ftp_reply(int fd, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0)
        (void)ftp_send_all(fd, buf, (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1);
}

void ftp_client_close(ftp_client *c)
{
    if (c->pasv_fd >= 0) close(c->pasv_fd);
    if (c->fd >= 0) close(c->fd);
    c->pasv_fd = -1;
    c->fd = -1;
}

int ftp_serve_for(const ftp_config *cfg, int duration_ms,
                  volatile int *bound_port, unsigned long *requests)
{
    ftp_srv s;
    ftp_client clients[FTP_MAX_CLIENTS];
    struct stat st;
    int i, rc = 0;

    memset(&s, 0, sizeof s);
    if (!cfg || !cfg->root || cfg->root[0] == '\0') return -1;
    if (cfg->port < 0 || cfg->port > 65535) return -1;
    if (!realpath(cfg->root, s.root)) return -1;
    if (stat(s.root, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    s.cfg = cfg;
    s.max = cfg->max_clients;
    if (s.max <= 0) s.max = 4;
    if (s.max > FTP_MAX_CLIENTS) s.max = FTP_MAX_CLIENTS;
    s.lfd = ftp_make_listener(cfg->port);
    if (s.lfd < 0) return -1;
    if (bound_port) *bound_port = ftp_socket_port(s.lfd);
    if (duration_ms > 0) s.deadline = (unsigned long long)(ftp_now_ms() + duration_ms);

    for (i = 0; i < FTP_MAX_CLIENTS; i++) {
        memset(&clients[i], 0, sizeof clients[i]);
        clients[i].fd = -1;
        clients[i].pasv_fd = -1;
    }

    while (!(cfg->stop && *cfg->stop) &&
           !(s.deadline && (unsigned long long)ftp_now_ms() >= s.deadline)) {
        struct pollfd pfd[1 + FTP_MAX_CLIENTS];
        int map[FTP_MAX_CLIENTS];
        int n = 1, r, k;

        pfd[0].fd = s.lfd;
        pfd[0].events = POLLIN;
        pfd[0].revents = 0;
        for (i = 0; i < s.max; i++) {
            if (clients[i].fd < 0) continue;
            map[n - 1] = i;
            pfd[n].fd = clients[i].fd;
            pfd[n].events = POLLIN;
            pfd[n].revents = 0;
            n++;
        }
        r = poll(pfd, (nfds_t)n, 200);
        if (r < 0) {
            if (errno == EINTR) continue;
            rc = -1;
            break;
        }
        if (r > 0 && (pfd[0].revents & POLLIN)) {
            int fd = accept(s.lfd, NULL, NULL);
            int slot = -1;
            if (fd >= 0) {
                for (i = 0; i < s.max; i++)
                    if (clients[i].fd < 0) { slot = i; break; }
                if (slot < 0) {
                    ftp_reply(fd, "421 Too many clients\r\n");
                    close(fd);
                } else {
                    ftp_client *c = &clients[slot];
                    int fl = fcntl(fd, F_GETFL, 0);
                    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
                    memset(c, 0, sizeof *c);
                    c->fd = fd;
                    c->pasv_fd = -1;
                    strcpy(c->cwd, "/");
                    c->last = time(NULL);
                    ftp_reply(fd, "220 Agent EJ FTP ready\r\n");
                }
            }
        }
        for (k = 0; r > 0 && k < n - 1; k++) {
            ftp_client *c = &clients[map[k]];
            int closed = 0;
            if (c->fd < 0 || pfd[k + 1].revents == 0) continue;
            if (pfd[k + 1].revents & (POLLERR | POLLNVAL)) {
                ftp_client_close(c);
                continue;
            }
            for (;;) {
                int rr = ftp_client_recv(c);
                if (rr < 0 || ftp_process_lines(&s, c) < 0) {
                    closed = 1;
                    break;
                }
                if (rr == 0) break;
            }
            if (closed) ftp_client_close(c);
        }
        for (i = 0; i < s.max; i++) {
            ftp_client *c = &clients[i];
            if (c->fd >= 0 && time(NULL) - c->last >= FTP_IDLE_SECONDS) {
                ftp_reply(c->fd, "421 Idle timeout\r\n");
                ftp_client_close(c);
            }
        }
    }

    for (i = 0; i < FTP_MAX_CLIENTS; i++) ftp_client_close(&clients[i]);
    close(s.lfd);
    if (requests) *requests = s.requests;
    return rc;
}

int ftp_serve(const ftp_config *cfg)
{
    return ftp_serve_for(cfg, 0, NULL, NULL);
}
