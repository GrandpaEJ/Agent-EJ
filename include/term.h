#ifndef AGENT_EJ_TERM_H
#define AGENT_EJ_TERM_H

/*
 * Minimal PTY terminal engine (POSIX C11, Linux/glibc and Android/bionic).
 *
 * A term_session owns one pseudo-terminal master plus the shell child that
 * runs on the slave side.  The child is a session leader with the slave as
 * its controlling terminal, so job control, line editing and isatty() behave
 * like a real terminal.  No libutil / forkpty dependency is used:
 * posix_openpt + grantpt + unlockpt + ptsname + fork/setsid/ioctl(TIOCSCTTY).
 *
 * Ownership and lifetime:
 *  - Every session is independent and holds no global state.  A session must
 *    not be used concurrently from several threads.
 *  - term_close() always releases the master, terminates the child process
 *    group if needed and reaps it; it never leaves a zombie owned by us.
 *  - term_exec() allocates the captured output with malloc(); the caller owns
 *    it and must free() it.
 *
 * Return conventions are documented per function.  All timeouts are in
 * milliseconds; a negative timeout means "wait indefinitely".
 */

#include <stddef.h>

/* Hard cap on bytes captured by term_exec() (extra output is drained and
 * discarded so a verbose child can still exit instead of blocking). */
#define TERM_EXEC_MAX_OUTPUT (4u * 1024u * 1024u)

typedef struct term_session term_session;

/* Open a PTY and exec `shell -c command`, or the shell itself when command is
 * NULL (interactive).  shell NULL/empty uses $SHELL, falling back to /bin/sh.
 * cols/rows <= 0 select 80x24; values above 65535 are clamped.  TERM is set
 * to "xterm-256color"; the rest of the environment is inherited.
 *
 * Returns NULL on failure (no child, no fd and no allocation is leaked). */
term_session *term_open(const char *shell, const char *command,
                        int cols, int rows);

/* Write to the master.  Returns the number of bytes written (> 0), possibly
 * less than n when the child stops reading, or -1 on error/invalid session.
 * Waits up to an internal bound for the terminal to drain. */
int term_write(term_session *t, const void *buf, size_t n);

/* Read pending output from the master.
 *   > 0  bytes read
 *     0  end of stream (all slave fds closed, including read(2) EIO)
 *    -2  no data before timeout_ms elapsed (0 checks the fd once)
 *    -1  invalid arguments or a real read/poll error
 * timeout_ms < 0 blocks until data, EOF or error. */
int term_read(term_session *t, void *buf, size_t n, int timeout_ms);

/* Change the terminal window size.  Returns 0 on success, -1 otherwise. */
int term_resize(term_session *t, int cols, int rows);

/* Reap and return the child status, normalized to:
 *   0..255  exit code, or 128 + signal number when killed by a signal
 *   -1      still running, timeout elapsed, or no session
 * The status is cached: later calls return the same value. */
int term_wait(term_session *t, int timeout_ms);

/* Close the master, kill the child's process group (SIGHUP, SIGTERM,
 * SIGKILL as needed) and reap it.  Safe on NULL.  The session is freed. */
void term_close(term_session *t);

/* One-shot convenience: run command with stdout+stderr on one PTY and capture
 * combined output.  The output is NUL-terminated and *out_len excludes that
 * NUL; output is capped at TERM_EXEC_MAX_OUTPUT bytes (the rest is drained).
 * *out, *out_len and *exit_code may each be NULL.
 *
 * Returns:
 *    0  command ran to completion; *exit_code is 0..255 (nonzero is normal)
 *    1  engine failure (bad command, PTY/fork/alloc/read failure)
 *    2  timeout; the child group was killed, *exit_code is set to 124 and the
 *       output captured so far is still returned
 *
 * A negative timeout waits forever; 0 expires immediately. */
int term_exec(const char *command, int timeout_ms, char **out,
              size_t *out_len, int *exit_code);

#endif /* AGENT_EJ_TERM_H */
