#ifndef EJ_FTP_CLIENT_H
#define EJ_FTP_CLIENT_H

/*
 * Minimal plaintext FTP client (RFC 959 subset) for LAN file sharing.
 * Pure POSIX C11, no TLS/FTPS, no external dependencies.
 *
 * Control replies may be multiline ("NNN-..." ... "NNN ..."); lines are
 * capped at 2 KiB.  Every socket read/write has a 30 s timeout.  Passive
 * data connections prefer EPSV and fall back to PASV; a PASV address of
 * 0.0.0.0 means "use the control connection's host".  Active mode (PORT)
 * is not implemented.  Downloads are streamed to a temporary file in the
 * target directory and renamed into place only after a 2xx completion.
 *
 * Remote paths are server-side and are not restricted here; arguments
 * containing CR/LF or other control characters are rejected.  Local paths
 * are used as given (downloads never derive a local name from a listing).
 */

#include <stddef.h>

typedef struct ftp_client ftp_client;

/* Connect, read the greeting, USER/PASS and set TYPE I.  Returns NULL on
 * failure and, when err is non-NULL, stores a bounded reason in err. */
ftp_client *ftp_connect(const char *host, int port, const char *user,
                        const char *pass, char *err, size_t errcap);

/* Best-effort QUIT, close sockets and free the client. */
void ftp_close(ftp_client *c);

/* 0 on success, -1 on failure.  The client stays usable after a refused
 * command (e.g. a missing file). */
int ftp_pwd(ftp_client *c, char *out, size_t cap);
int ftp_cwd(ftp_client *c, const char *dir);

/* LIST (falling back to NLST) into a malloc'd array of
 * "name<TAB>size<TAB>kind" lines, kind being d (directory), l (symlink)
 * or f (file); NLST entries use size -1 and kind f.  On success *names
 * and *count are set; the caller frees every string and the array.  On
 * failure *names is NULL and *count is 0. */
int ftp_list(ftp_client *c, const char *dir, char ***names, int *count);

/* Atomic download: temp file in the local directory, then rename. */
int ftp_download(ftp_client *c, const char *remote, const char *local);
/* Stream a local file to STOR on the server. */
int ftp_upload(ftp_client *c, const char *local, const char *remote);
int ftp_delete(ftp_client *c, const char *remote);
int ftp_rename(ftp_client *c, const char *from, const char *to);
int ftp_mkdir(ftp_client *c, const char *dir);

/* Text of the most recent failure ("" if none).  Valid until the next
 * operation or ftp_close(). */
const char *ftp_error(const ftp_client *c);

/*
 * Private split interface: only ftp_client*.c define FTP_CLIENT_BUILD
 * before including this header.  Consumers use the public functions above.
 */
#ifdef FTP_CLIENT_BUILD

#ifndef FTPC_LINE_MAX
#define FTPC_LINE_MAX 2048
#endif
#ifndef FTPC_TIMEOUT_SEC
#define FTPC_TIMEOUT_SEC 30
#endif
#ifndef FTPC_IO_BUF
#define FTPC_IO_BUF (64 * 1024)
#endif
#define FTPC_LIST_MAX 4096
#define FTPC_LIST_BYTES (8ULL * 1024ULL * 1024ULL)

struct ftp_client {
    int fd;                     /* control socket, -1 when closed */
    int code;                   /* last reply code */
    int logged;
    int pasv_port;              /* port from EPSV/PASV */
    int rpos, rlen;             /* control read buffer */
    char rbuf[1024];
    char host[256];             /* control host, reused by EPSV */
    char data_ip[256];          /* EPSV host or PASV-provided address */
    char msg[512];              /* last reply text */
    char err[256];              /* last failure text */
};

/* Control helpers (ftp_client.c). */
void ftp_c_error(ftp_client *c, const char *fmt, ...);
int ftp_c_arg_ok(const char *s);
int ftp_c_read_reply(ftp_client *c);
int ftp_c_cmd(ftp_client *c, const char *fmt, ...);

/* Data helpers (ftp_client_data.c). */
int ftp_c_connect(const char *host, int port);
int ftp_c_passive(ftp_client *c);

#endif /* FTP_CLIENT_BUILD */

#endif /* EJ_FTP_CLIENT_H */
