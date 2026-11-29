#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include "term.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define TERM_WRITE_TIMEOUT_MS 10000
#define TERM_FD_LIMIT 4096

struct term_session { int master; pid_t pid; int status; int reaped; };

static long long now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int set_winsize(int fd, int cols, int rows) {
    struct winsize ws = { .ws_col = (unsigned short)cols,
                          .ws_row = (unsigned short)rows };
    return ioctl(fd, TIOCSWINSZ, &ws);
}

/* Child side after fork: new session, controlling tty, stdio on slave. */
static void child_exec(const char *shell, const char *command, int slave) {
    if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) != 0) _exit(127);
    if (dup2(slave, 0) < 0 || dup2(slave, 1) < 0 || dup2(slave, 2) < 0)
        _exit(127);
    long maxfd = sysconf(_SC_OPEN_MAX);
    if (maxfd < 0 || maxfd > TERM_FD_LIMIT) maxfd = TERM_FD_LIMIT;
    for (int fd = 3; fd < (int)maxfd; fd++) close(fd);

    /* exec() resets caught signals but keeps ignored/blocked ones: undo both. */
    (void)signal(SIGPIPE, SIG_DFL);
    (void)signal(SIGCHLD, SIG_DFL);
    sigset_t none;
    sigemptyset(&none);
    (void)sigprocmask(SIG_SETMASK, &none, NULL);

    setenv("TERM", "xterm-256color", 1);
    if (command) execl(shell, shell, "-c", command, (char *)NULL);
    else execl(shell, shell, (char *)NULL);
    _exit(127);
}

term_session *term_open(const char *shell, const char *command,
                        int cols, int rows) {
    if (!shell || !*shell) shell = getenv("SHELL");
    if (!shell || !*shell) shell = "/bin/sh";
    if (cols <= 0) cols = 80;
    if (rows <= 0) rows = 24;
    if (cols > 65535) cols = 65535;
    if (rows > 65535) rows = 65535;

    int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (master < 0) return NULL;
    if (set_nonblock(master) != 0) { close(master); return NULL; }
    if (grantpt(master) != 0 || unlockpt(master) != 0) { close(master); return NULL; }
    const char *name = ptsname(master);
    char path[128];
    if (!name || strlen(name) >= sizeof(path)) { close(master); return NULL; }
    strcpy(path, name);
    int slave = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (slave < 0) { close(master); return NULL; }
    (void)set_winsize(slave, cols, rows);

    term_session *t = calloc(1, sizeof(*t));
    if (!t) { close(slave); close(master); return NULL; }
    pid_t pid = fork();
    if (pid < 0) { free(t); close(slave); close(master); return NULL; }
    if (pid == 0) {
        close(master);
        child_exec(shell, command, slave);
    }
    close(slave);
    t->master = master;
    t->pid = pid;
    return t;
}

int term_write(term_session *t, const void *buf, size_t n) {
    if (!t || t->master < 0 || (!buf && n > 0)) return -1;
    const unsigned char *p = buf;
    size_t off = 0;
    long long deadline = now_ms() + TERM_WRITE_TIMEOUT_MS;

    while (off < n) {
        ssize_t w = write(t->master, p + off, n - off);
        if (w > 0) { off += (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            long long left = deadline - now_ms();
            if (left <= 0) break;
            struct pollfd pfd = { t->master, POLLOUT, 0 };
            int r = poll(&pfd, 1, (int)left);
            if (r > 0) continue;
            if (r == 0) break;
            if (errno == EINTR) continue;
        }
        return off > 0 ? (int)off : -1;
    }
    return (int)off;
}

int term_read(term_session *t, void *buf, size_t n, int timeout_ms) {
    if (!t || t->master < 0 || (!buf && n > 0)) return -1;
    if (n == 0) return 0;
    long long deadline = timeout_ms >= 0 ? now_ms() + timeout_ms : -1;
    int saw_hangup = 0;

    for (;;) {
        ssize_t r = read(t->master, buf, n);
        if (r > 0) return (int)r;
        if (r == 0) return 0;
        if (errno == EINTR) continue;
        if (errno == EIO) return 0;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return -1;

        int wait = -1;
        if (deadline >= 0) {
            long long left = deadline - now_ms();
            if (left <= 0) return -2;
            wait = (int)left;
        }
        struct pollfd pfd = { t->master, POLLIN, 0 };
        int pr = poll(&pfd, 1, wait);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr == 0) return -2;
        if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
            if (saw_hangup) return 0;
            saw_hangup = 1;
        }
    }
}

int term_resize(term_session *t, int cols, int rows) {
    if (!t || t->master < 0 || cols <= 0 || rows <= 0) return -1;
    return set_winsize(t->master, cols, rows) == 0 ? 0 : -1;
}

static int decode_status(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

int term_wait(term_session *t, int timeout_ms) {
    if (!t || t->pid <= 0) return -1;
    if (t->reaped) return decode_status(t->status);
    long long deadline = timeout_ms >= 0 ? now_ms() + timeout_ms : -1;

    for (;;) {
        int status = 0;
        pid_t r = waitpid(t->pid, &status, WNOHANG);
        if (r == t->pid) {
            t->status = status;
            t->reaped = 1;
            return decode_status(status);
        }
        if (r < 0 && errno != EINTR) {
            if (errno == ECHILD) t->reaped = 1;
            return -1;
        }
        int wait = 10;
        if (deadline >= 0) {
            long long left = deadline - now_ms();
            if (left <= 0) return -1;
            if (left < wait) wait = (int)left;
        }
        (void)poll(NULL, 0, wait);
    }
}

void term_close(term_session *t) {
    if (!t) return;
    if (t->pid > 0 && !t->reaped) {
        (void)kill(-t->pid, SIGHUP);
        (void)term_wait(t, 100);
        if (!t->reaped) {
            (void)kill(-t->pid, SIGKILL);
            (void)kill(t->pid, SIGKILL);
            (void)term_wait(t, 1000);
        }
        if (!t->reaped) {
            int status = 0;
            pid_t r;
            do r = waitpid(t->pid, &status, 0); while (r < 0 && errno == EINTR);
            if (r == t->pid) { t->status = status; t->reaped = 1; }
        }
    }
    if (t->master >= 0) close(t->master);
    free(t);
}

int term_exec(const char *command, int timeout_ms, char **out,
              size_t *out_len, int *exit_code) {
    if (out) *out = NULL;
    if (out_len) *out_len = 0;
    if (exit_code) *exit_code = -1;
    if (!command) return 1;

    term_session *t = term_open(NULL, command, 80, 24);
    if (!t) return 1;
    char *buf = malloc((size_t)TERM_EXEC_MAX_OUTPUT + 1);
    if (!buf) { term_close(t); return 1; }

    size_t len = 0;
    char sink[4096];
    long long deadline = timeout_ms >= 0 ? now_ms() + timeout_ms : -1;
    int timed_out = 0, failed = 0;

    for (;;) {
        if (deadline >= 0 && now_ms() >= deadline) { timed_out = 1; break; }
        int wait = deadline >= 0 ? (int)(deadline - now_ms()) : -1;
        char *dst = len < TERM_EXEC_MAX_OUTPUT ? buf + len : sink;
        size_t room = dst == sink ? sizeof(sink)
                                  : (size_t)TERM_EXEC_MAX_OUTPUT - len;
        int r = term_read(t, dst, room, wait);
        if (r > 0) {
            if (dst != sink) len += (size_t)r;
            continue;
        }
        if (r == 0) break;
        if (r == -2) {
            if (deadline >= 0 && now_ms() >= deadline) { timed_out = 1; break; }
            continue;
        }
        failed = 1;
        break;
    }

    buf[len] = '\0';
    int rc = 0;
    if (timed_out) {
        (void)kill(-t->pid, SIGKILL);
        rc = 2;
    } else if (failed) {
        rc = 1;
    } else {
        int wait = 1000;
        if (deadline >= 0) {
            long long left = deadline - now_ms();
            wait = left > 0 ? (int)left : 0;
        }
        int code = term_wait(t, wait);
        if (code < 0) {
            (void)kill(-t->pid, SIGKILL);
            timed_out = 1;
            rc = 2;
        } else if (exit_code) {
            *exit_code = code;
        }
    }
    if (timed_out && exit_code) *exit_code = 124;
    term_close(t);

    if (failed) { free(buf); return 1; }
    if (out_len) *out_len = len;
    if (out) *out = buf;
    else free(buf);
    return rc;
}
