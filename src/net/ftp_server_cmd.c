#define FTP_SERVER_BUILD
#include "ftp_server.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int ftp_client_recv(ftp_client *c)
{
    char tmp[1024];
    ssize_t n = recv(c->fd, tmp, sizeof tmp, 0);
    if (n == 0) return -1;
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        return -1;
    }
    c->last = time(NULL);
    if (c->line_len + (size_t)n >= sizeof c->line) {
        c->line_len = 0;
        ftp_reply(c->fd, "500 Command line too long\r\n");
        return 0;
    }
    memcpy(c->line + c->line_len, tmp, (size_t)n);
    c->line_len += (size_t)n;
    return 1;
}

int ftp_process_lines(ftp_srv *s, ftp_client *c)
{
    for (;;) {
        char *nl = memchr(c->line, '\n', c->line_len);
        size_t len, used, i;
        int bad = 0;
        if (!nl) return 0;
        len = (size_t)(nl - c->line);
        used = len + 1;
        if (len && c->line[len - 1] == '\r') len--;
        c->line[len] = '\0';
        for (i = 0; i < len; i++) {
            unsigned char ch = (unsigned char)c->line[i];
            if (ch < 0x20 || ch == 0x7f) bad = 1;
        }
        if (bad) ftp_reply(c->fd, "501 Control characters rejected\r\n");
        else if (len) ftp_handle_cmd(s, c, c->line);
        memmove(c->line, nl + 1, c->line_len - used);
        c->line_len -= used;
        if (c->fd < 0) return -1;
    }
}

void ftp_cmd_size(ftp_srv *s, ftp_client *c, const char *arg)
{
    char real[PATH_MAX];
    struct stat st;
    if (ftp_resolve(s->root, c->cwd, arg, 0, real, sizeof real) == 0 &&
        stat(real, &st) == 0 && S_ISREG(st.st_mode))
        ftp_reply(c->fd, "213 %lld\r\n", (long long)st.st_size);
    else
        ftp_reply(c->fd, "550 File unavailable\r\n");
}

void ftp_cmd_mdtm(ftp_srv *s, ftp_client *c, const char *arg)
{
    char real[PATH_MAX], date[32];
    struct stat st;
    struct tm tm;
    if (ftp_resolve(s->root, c->cwd, arg, 0, real, sizeof real) != 0 ||
        stat(real, &st) != 0 || !gmtime_r(&st.st_mtime, &tm) ||
        strftime(date, sizeof date, "%Y%m%d%H%M%S", &tm) == 0) {
        ftp_reply(c->fd, "550 File unavailable\r\n");
        return;
    }
    ftp_reply(c->fd, "213 %s\r\n", date);
}

void ftp_cmd_user(ftp_srv *s, ftp_client *c, const char *arg)
{
    int anon = !s->cfg->user || s->cfg->user[0] == '\0';
    c->user_ok = anon || (arg[0] && strcmp(arg, s->cfg->user) == 0);
    c->logged = anon;
    ftp_reply(c->fd, "%s", c->user_ok ? "331 Password required\r\n"
                                      : "530 Login incorrect\r\n");
}

void ftp_cmd_pass(ftp_srv *s, ftp_client *c, const char *arg)
{
    int anon = !s->cfg->user || s->cfg->user[0] == '\0';
    const char *want = s->cfg->pass ? s->cfg->pass : "";
    if (anon || (c->user_ok && strcmp(arg, want) == 0)) {
        c->logged = 1;
        c->fails = 0;
        ftp_reply(c->fd, "230 Login successful\r\n");
        return;
    }
    if (++c->fails >= 3) {
        ftp_reply(c->fd, "421 Too many failed logins\r\n");
        ftp_client_close(c);
    } else {
        ftp_reply(c->fd, "530 Login incorrect\r\n");
    }
}

void ftp_cmd_port(ftp_client *c, const char *arg)
{
    unsigned v[6] = {0, 0, 0, 0, 0, 0};
    const char *p = arg;
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    struct sockaddr_in a;
    const unsigned char *m;
    int i;
    for (i = 0; i < 6; i++) {
        char *end;
        unsigned long x;
        if (*p == '\0') break;
        errno = 0;
        x = strtoul(p, &end, 10);
        if (end == p || errno != 0 || x > 255) break;
        v[i] = (unsigned)x;
        p = end;
        if (*p == ',') p++;
        else if (*p != '\0') break;
    }
    if (i != 6 || *p != '\0' ||
        getpeername(c->fd, (struct sockaddr *)&ss, &sl) != 0) {
        ftp_reply(c->fd, "501 Bad PORT syntax\r\n");
        return;
    }
    if (ss.ss_family == AF_INET) {
        m = (const unsigned char *)&((struct sockaddr_in *)&ss)->sin_addr;
    } else if (ss.ss_family == AF_INET6 &&
               IN6_IS_ADDR_V4MAPPED(&((struct sockaddr_in6 *)&ss)->sin6_addr)) {
        m = ((struct sockaddr_in6 *)&ss)->sin6_addr.s6_addr + 12;
    } else {
        ftp_reply(c->fd, "502 Use EPSV\r\n");
        return;
    }
    if (m[0] != v[0] || m[1] != v[1] || m[2] != v[2] || m[3] != v[3]) {
        ftp_reply(c->fd, "501 PORT address mismatch\r\n");
        return;
    }
    if (c->pasv_fd >= 0) {
        close(c->pasv_fd);
        c->pasv_fd = -1;
    }
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    memcpy(&a.sin_addr, m, 4);
    a.sin_port = htons((uint16_t)(v[4] * 256 + v[5]));
    memset(&c->active, 0, sizeof c->active);
    memcpy(&c->active, &a, sizeof a);
    c->active_len = sizeof a;
    ftp_reply(c->fd, "200 PORT command successful\r\n");
}
void ftp_handle_cmd(ftp_srv *s, ftp_client *c, char *line)
{
    char *arg = strchr(line, ' ');
    if (arg) {
        *arg++ = '\0';
        while (*arg == ' ') arg++;
    } else {
        arg = (char *)"";
    }
    s->requests++;
    if (strcasecmp(line, "USER") == 0) { ftp_cmd_user(s, c, arg); return; }
    if (strcasecmp(line, "PASS") == 0) { ftp_cmd_pass(s, c, arg); return; }
    if (strcasecmp(line, "QUIT") == 0) {
        ftp_reply(c->fd, "221 Goodbye\r\n");
        ftp_client_close(c);
        return;
    }
    if (strcasecmp(line, "FEAT") == 0) {
        ftp_reply(c->fd, "211-Features:\r\n SIZE\r\n MDTM\r\n UTF8\r\n PASV\r\n EPSV\r\n211 End\r\n");
        return;
    }
    if (strcasecmp(line, "SYST") == 0) {
        ftp_reply(c->fd, "215 UNIX Type: L8\r\n");
        return;
    }
    if (strcasecmp(line, "NOOP") == 0) {
        ftp_reply(c->fd, "200 OK\r\n");
        return;
    }
    if (!c->logged) {
        ftp_reply(c->fd, "530 Please login\r\n");
        return;
    }
    if (strcasecmp(line, "PWD") == 0 || strcasecmp(line, "XPWD") == 0) {
        ftp_reply(c->fd, "257 \"%s\" is current directory\r\n", c->cwd);
    } else if (strcasecmp(line, "CWD") == 0 || strcasecmp(line, "XCWD") == 0) {
        ftp_cmd_cwd(s, c, arg);
    } else if (strcasecmp(line, "CDUP") == 0 || strcasecmp(line, "XCUP") == 0) {
        ftp_cmd_cdup(c);
    } else if (strcasecmp(line, "TYPE") == 0) {
        if (strcasecmp(arg, "I") == 0 || strcasecmp(arg, "A") == 0 ||
            strcasecmp(arg, "L 8") == 0)
            ftp_reply(c->fd, "200 Type set\r\n");
        else
            ftp_reply(c->fd, "504 Type not supported\r\n");
    } else if (strcasecmp(line, "MODE") == 0) {
        ftp_reply(c->fd, strcasecmp(arg, "S") == 0 ? "200 Mode S\r\n"
                                                   : "504 Mode not supported\r\n");
    } else if (strcasecmp(line, "STRU") == 0) {
        ftp_reply(c->fd, strcasecmp(arg, "F") == 0 ? "200 Structure F\r\n"
                                                   : "504 Structure not supported\r\n");
    } else if (strcasecmp(line, "PASV") == 0) {
        ftp_cmd_pasv(c, 0);
    } else if (strcasecmp(line, "EPSV") == 0) {
        ftp_cmd_pasv(c, 1);
    } else if (strcasecmp(line, "PORT") == 0) {
        ftp_cmd_port(c, arg);
    } else if (strcasecmp(line, "LIST") == 0) {
        ftp_cmd_list(s, c, arg, 0);
    } else if (strcasecmp(line, "NLST") == 0) {
        ftp_cmd_list(s, c, arg, 1);
    } else if (strcasecmp(line, "RETR") == 0) {
        ftp_cmd_retr(s, c, arg);
    } else if (strcasecmp(line, "STOR") == 0) {
        ftp_cmd_stor(s, c, arg);
    } else if (strcasecmp(line, "SIZE") == 0) {
        ftp_cmd_size(s, c, arg);
    } else if (strcasecmp(line, "MDTM") == 0) {
        ftp_cmd_mdtm(s, c, arg);
    } else if (strcasecmp(line, "DELE") == 0) {
        ftp_cmd_dele(s, c, arg);
    } else if (strcasecmp(line, "RNFR") == 0) {
        ftp_cmd_rnfr(s, c, arg);
    } else if (strcasecmp(line, "RNTO") == 0) {
        ftp_cmd_rnto(s, c, arg);
    } else if (strcasecmp(line, "MKD") == 0 || strcasecmp(line, "XMKD") == 0) {
        ftp_cmd_mkd(s, c, arg);
    } else if (strcasecmp(line, "RMD") == 0 || strcasecmp(line, "XRMD") == 0) {
        ftp_cmd_rmd(s, c, arg);
    } else if (strcasecmp(line, "OPTS") == 0) {
        ftp_reply(c->fd, strncasecmp(arg, "UTF8", 4) == 0
                             ? "200 UTF8 enabled\r\n"
                             : "501 Option not supported\r\n");
    } else if (strcasecmp(line, "ABOR") == 0) {
        ftp_reply(c->fd, "226 No transfer in progress\r\n");
    } else {
        ftp_reply(c->fd, "500 Unknown command\r\n");
    }
}
