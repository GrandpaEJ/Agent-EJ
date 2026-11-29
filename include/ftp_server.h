#ifndef EJ_FTP_SERVER_H
#define EJ_FTP_SERVER_H

/*
 * Minimal read/write FTP server (RFC 959 subset) for sharing one directory
 * over the local network.  Pure POSIX C11, no TLS/FTPS, no external deps.
 *
 * Safety limits:
 *  - paths are resolved with realpath() and must stay below cfg->root;
 *    "..", absolute escapes, control characters and symlink escapes are
 *    rejected (550), symlinks that stay inside the root are allowed.
 *  - cfg->port == 0 binds an ephemeral port.  ftp_serve_for() publishes the
 *    actual port through *bound_port as soon as the listener is ready, so a
 *    caller running it in another thread can discover it before serving.
 *  - at most cfg->max_clients control connections (default 4, capped at 8);
 *    one synchronous data transfer per control connection, passive mode is
 *    the primary path (PORT is supported for IPv4, EPRT is not).
 *  - control connections idle out after 30 s (compile-time FTP_IDLE_SECONDS
 *    may lower/raise it for tests); data connects and transfers time out.
 *
 * ftp_serve() blocks until *cfg->stop becomes non-zero and returns 0, or
 * returns -1 for invalid configuration / socket setup failures.
 */

typedef struct {
    const char *root;       /* directory to serve (required) */
    int port;               /* default 2121; 0 = ephemeral */
    const char *user;       /* NULL/empty = anonymous */
    const char *pass;       /* password for user (empty if NULL) */
    int read_only;          /* refuse STOR/DELE/RNFR/RNTO/MKD/RMD */
    int max_clients;        /* default 4; clamped to 1..8 */
    volatile int *stop;     /* optional; non-zero asks the server to stop */
} ftp_config;

/* Serve until stopped.  0 on clean stop, -1 on error. */
int ftp_serve(const ftp_config *cfg);

/* 1 if an IPv4 or IPv6 listener can bind the port, 0 otherwise. */
int ftp_probe(int port);

/*
 * Bounded-duration variant used by the blocking `ftp_serve` tool and tests.
 * duration_ms > 0 stops cleanly after that many milliseconds; <= 0 serves
 * until *cfg->stop (like ftp_serve).  *bound_port, when non-NULL, receives the
 * actual listener port right after bind (usable with cfg->port == 0).
 * *requests, when non-NULL, receives the number of complete control commands
 * processed.  Returns 0 on a clean stop/deadline, -1 on error.
 */
int ftp_serve_for(const ftp_config *cfg, int duration_ms,
                  volatile int *bound_port, unsigned long *requests);

/*
 * Private split interface: only ftp_server*.c define FTP_SERVER_BUILD before
 * including this header.  Consumers use the public functions above only.
 */
#ifdef FTP_SERVER_BUILD

#include <limits.h>
#include <netinet/in.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef NAME_MAX
#define NAME_MAX 255
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef FTP_IDLE_SECONDS
#define FTP_IDLE_SECONDS 30
#endif

#define FTP_MAX_CLIENTS 8
#define FTP_LINE_MAX 2048
#define FTP_DATA_WAIT 10
#define FTP_IO_WAIT 30

typedef struct {
    int fd, logged, user_ok, fails, pasv_fd;
    struct sockaddr_storage active;
    socklen_t active_len;
    char line[FTP_LINE_MAX];
    size_t line_len;
    char cwd[PATH_MAX];
    char rnfr[PATH_MAX];
    time_t last;
} ftp_client;

typedef struct {
    const ftp_config *cfg;
    char root[PATH_MAX];
    int lfd, max;
    unsigned long requests;
    unsigned long long deadline;
} ftp_srv;

long long ftp_now_ms(void);
int ftp_io_wait(int fd, short ev, int ms);
int ftp_send_all(int fd, const void *buf, size_t len);
int ftp_write_all(int fd, const void *buf, size_t len);
void ftp_reply(int fd, const char *fmt, ...);
void ftp_client_close(ftp_client *c);
int ftp_make_listener(int port);
int ftp_socket_port(int fd);

int ftp_client_recv(ftp_client *c);
int ftp_process_lines(ftp_srv *s, ftp_client *c);
void ftp_handle_cmd(ftp_srv *s, ftp_client *c, char *line);
void ftp_cmd_user(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_pass(ftp_srv *s, ftp_client *c, const char *arg);

void ftp_cmd_pasv(ftp_client *c, int epsv);
void ftp_cmd_port(ftp_client *c, const char *arg);
int ftp_data_open(ftp_srv *s, ftp_client *c);
void ftp_cmd_list(ftp_srv *s, ftp_client *c, const char *arg, int names_only);
void ftp_cmd_retr(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_stor(ftp_srv *s, ftp_client *c, const char *arg);

int ftp_vpath(const char *cwd, const char *arg, char *out, size_t cap);
int ftp_resolve(const char *root, const char *cwd, const char *arg,
                int missing, char *out, size_t cap);
int ftp_send_listing(int dfd, const char *path, int names_only);
int ftp_send_file(int dfd, int ffd, volatile int *stop);
void ftp_cmd_cwd(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_cdup(ftp_client *c);
void ftp_cmd_size(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_mdtm(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_dele(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_rnfr(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_rnto(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_mkd(ftp_srv *s, ftp_client *c, const char *arg);
void ftp_cmd_rmd(ftp_srv *s, ftp_client *c, const char *arg);

#endif /* FTP_SERVER_BUILD */

#endif /* EJ_FTP_SERVER_H */
