/* Standalone PTY engine tests; built by tests/test_term.sh (ASan/UBSan). */
#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include "cJSON.h"
#include "term.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

char *execute_term_exec(cJSON *args);

static int failures;

static void check(int cond, const char *what) {
    if (cond) {
        printf("ok - %s\n", what);
    } else {
        fprintf(stderr, "FAIL - %s\n", what);
        failures++;
    }
}

static long long now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int fd_count(void) {
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] != '.') n++;
    }
    closedir(d);
    return n;
}

static int read_until(term_session *t, const char *needle, int timeout_ms) {
    char buf[16384];
    size_t len = 0;
    long long deadline = now_ms() + timeout_ms;
    while (len + 1 < sizeof(buf)) {
        long long left = deadline - now_ms();
        if (left <= 0) break;
        int r = term_read(t, buf + len, sizeof(buf) - 1 - len, (int)left);
        if (r <= 0) break;
        len += (size_t)r;
        buf[len] = '\0';
        if (strstr(buf, needle)) return 1;
    }
    return 0;
}

static void test_basic(void) {
    char *out = NULL;
    size_t len = 0;
    int code = -1;
    int rc = term_exec("printf hello", 5000, &out, &len, &code);
    check(rc == 0 && code == 0 && len == 5 && out &&
          memcmp(out, "hello", 5) == 0, "printf hello, exit 0");
    free(out);

    rc = term_exec("printf %s \"$TERM\"", 5000, &out, &len, &code);
    check(rc == 0 && code == 0 && out && strcmp(out, "xterm-256color") == 0,
          "TERM=xterm-256color");
    free(out);

    rc = term_exec("exit 7", 5000, &out, &len, &code);
    check(rc == 0 && code == 7, "exit 7 propagates");
    free(out);

    rc = term_exec("printf out; printf err >&2; printf end", 5000,
                   &out, &len, &code);
    check(rc == 0 && code == 0 && len == 9 && out &&
          memcmp(out, "outerrend", 9) == 0, "interleaved stdout/stderr order");
    free(out);
}

static int test_stty(int *resized) {
    *resized = 0;
    char *out = NULL;
    size_t len = 0;
    int code = -1;
    int rc = term_exec("command -v stty >/dev/null 2>&1 && stty size",
                       5000, &out, &len, &code);
    int ok = rc == 0 && code == 0 && out && strstr(out, "24 80") != NULL;
    check(ok, "stty size sees 80x24");
    free(out);
    if (!ok) {
        printf("skip - stty unavailable or window size unsupported\n");
        return 0;
    }
    *resized = 1;
    return 1;
}

static void test_resize(void) {
    term_session *t = term_open("/bin/sh", NULL, 80, 24);
    if (!t) {
        check(0, "interactive shell for resize");
        return;
    }
    check(term_resize(t, 100, 40) == 0, "term_resize succeeds");
    check(term_write(t, "stty size\n", 10) == 10, "resize write");
    check(read_until(t, "40 100", 3000), "stty size sees resized 100x40");
    (void)term_write(t, "exit\n", 5);
    (void)term_wait(t, 3000);
    term_close(t);
}

static void test_timeout(void) {
    char *out = NULL;
    size_t len = 0;
    int code = -1;
    long long start = now_ms();
    int rc = term_exec("sleep 5", 300, &out, &len, &code);
    long long elapsed = now_ms() - start;
    check(rc == 2 && code == 124 && out != NULL && elapsed < 2500,
          "timeout kills sleep and returns 124");
    free(out);
}

static void test_large(void) {
    char *out = NULL;
    size_t len = 0;
    int code = -1;
    int rc = term_exec("dd if=/dev/zero bs=65536 count=80 2>/dev/null",
                       20000, &out, &len, &code);
    check(rc == 0 && code == 0 && out && len == TERM_EXEC_MAX_OUTPUT,
          "large output capped at 4 MiB");
    free(out);
}

static void test_interactive(void) {
    term_session *t = term_open("/bin/sh", NULL, 80, 24);
    if (!t) {
        check(0, "interactive shell opens");
        return;
    }
    check(1, "interactive shell opens");
    check(term_write(t, "echo READY\n", 11) == 11, "interactive write");
    check(read_until(t, "READY", 3000), "interactive echo/read");
    check(term_write(t, "exit\n", 5) == 5, "interactive exit write");
    check(term_wait(t, 3000) == 0, "interactive shell exit status");
    term_close(t);
}

static void test_read_timeout(void) {
    term_session *t = term_open("/bin/sh", "sleep 30", 80, 24);
    if (!t) {
        check(0, "open for read timeout");
        return;
    }
    char c;
    check(term_read(t, &c, 1, 0) == -2, "term_read timeout returns -2");
    term_close(t);
}

static void test_close_running(void) {
    term_session *t = term_open("/bin/sh", "sleep 30", 80, 24);
    if (!t) {
        check(0, "open for close test");
        return;
    }
    long long start = now_ms();
    term_close(t);
    long long elapsed = now_ms() - start;
    check(elapsed < 2500, "term_close reaps a running child promptly");
    errno = 0;
    int st = 0;
    pid_t r = waitpid(-1, &st, WNOHANG);
    check(r == -1 && errno == ECHILD, "term_close leaves no zombie");
}

static void test_tool(void) {
    cJSON *args = cJSON_CreateObject();
    if (!args) {
        check(0, "tool JSON");
        return;
    }
    cJSON_AddStringToObject(args, "command", "printf tool");
    cJSON_AddNumberToObject(args, "timeout_ms", 5000);
    char *js = execute_term_exec(args);
    cJSON_Delete(args);
    cJSON *root = js ? cJSON_Parse(js) : NULL;
    free(js);
    cJSON *status = root ? cJSON_GetObjectItem(root, "status") : NULL;
    cJSON *code = root ? cJSON_GetObjectItem(root, "exit_code") : NULL;
    cJSON *out = root ? cJSON_GetObjectItem(root, "output") : NULL;
    check(root && cJSON_IsNumber(status) && status->valueint == 0 &&
          cJSON_IsNumber(code) && code->valueint == 0 &&
          cJSON_IsString(out) && strcmp(out->valuestring, "tool") == 0,
          "tool term_exec JSON");
    cJSON_Delete(root);
}

static void test_fds(void) {
    int before = fd_count();
    int ok = 1;
    for (int i = 0; i < 5; i++) {
        char *out = NULL;
        size_t len = 0;
        int code = -1;
        int rc = term_exec("printf x", 5000, &out, &len, &code);
        if (rc != 0 || code != 0 || len != 1) ok = 0;
        free(out);
    }
    int after = fd_count();
    check(ok && before >= 0 && before == after, "no fd leak across term_exec");
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    int resized = 0;
    test_basic();
    if (test_stty(&resized)) test_resize();
    test_timeout();
    test_large();
    test_interactive();
    test_read_timeout();
    test_close_running();
    test_tool();
    test_fds();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("all term tests passed\n");
    return 0;
}
