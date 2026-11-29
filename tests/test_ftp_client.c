/*
 * test_ftp_client.c - C client against the native FTP server in a thread.
 * Usage: test_ftp_client WORKDIR
 */
#define _POSIX_C_SOURCE 200809L

#include "ftp_client.h"
#include "ftp_server.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define T_PATH 2048
#define T_BLOB 70000

static volatile int g_stop, g_bound;
static ftp_config g_cfg;
static int g_fail;

static void check(int ok, const char *what)
{
    if (ok) {
        printf("ok %s\n", what);
    } else {
        fprintf(stderr, "FAIL %s\n", what);
        g_fail++;
    }
}

static void *server_main(void *arg)
{
    (void)arg;
    (void)ftp_serve_for(&g_cfg, 0, &g_bound, NULL);
    return NULL;
}

static int write_file(const char *path, const void *data, size_t len)
{
    const unsigned char *p = data;
    size_t off = 0;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    while (off < len) {
        ssize_t n = write(fd, p + off, len - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            close(fd);
            return -1;
        }
        off += (size_t)n;
    }
    return close(fd);
}

static int same_file(const char *path, const unsigned char *data, size_t len)
{
    unsigned char buf[8192];
    size_t off = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    while (off < len) {
        ssize_t n = read(fd, buf, sizeof buf);
        size_t take;
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            close(fd);
            return 0;
        }
        take = (size_t)n < len - off ? (size_t)n : len - off;
        if (memcmp(buf, data + off, take) != 0) {
            close(fd);
            return 0;
        }
        off += take;
    }
    {
        ssize_t n;
        do n = read(fd, buf, 1);
        while (n < 0 && errno == EINTR);
        if (n != 0) {
            close(fd);
            return 0;
        }
    }
    close(fd);
    return 1;
}

static int has_entry(char **names, int count, const char *name)
{
    size_t n = strlen(name);
    int i;
    for (i = 0; i < count; i++)
        if (strncmp(names[i], name, n) == 0 && names[i][n] == '\t')
            return 1;
    return 0;
}

static void free_names(char **names, int count)
{
    int i;
    for (i = 0; i < count; i++) free(names[i]);
    free(names);
}

int main(int argc, char **argv)
{
    char root[1024], src[T_PATH], dst[T_PATH], out[T_PATH], err[256];
    const char hello[] = "hello ftp\n";
    unsigned char *blob;
    pthread_t thread;
    ftp_client *c;
    char **names = NULL;
    int count = 0, i, port;

    if (argc != 2) {
        fprintf(stderr, "usage: %s WORKDIR\n", argv[0]);
        return 2;
    }
    blob = malloc(T_BLOB);
    if (!blob) return 2;
    for (i = 0; i < T_BLOB; i++) blob[i] = (unsigned char)(i * 31 + 7);
    (void)mkdir(argv[1], 0700);
    snprintf(root, sizeof root, "%s/root", argv[1]);
    if (mkdir(root, 0700) != 0 && errno != EEXIST) return 2;
    snprintf(out, sizeof out, "%s/sub", root);
    if (mkdir(out, 0700) != 0 && errno != EEXIST) return 2;
    snprintf(out, sizeof out, "%s/hello.txt", root);
    if (write_file(out, hello, sizeof hello - 1) != 0) return 2;
    snprintf(out, sizeof out, "%s/sub/nested.txt", root);
    if (write_file(out, hello, sizeof hello - 1) != 0) return 2;
    snprintf(src, sizeof src, "%s/src.bin", argv[1]);
    if (write_file(src, blob, T_BLOB) != 0) return 2;

    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.root = root;
    g_cfg.port = 0;
    g_cfg.user = "test";
    g_cfg.pass = "secret";
    g_cfg.max_clients = 4;
    g_cfg.stop = &g_stop;
    if (pthread_create(&thread, NULL, server_main, NULL) != 0) return 2;
    for (i = 0; i < 500 && !g_bound; i++) {
        struct timespec ts = {0, 10000000L};
        nanosleep(&ts, NULL);
    }
    if (!g_bound) {
        g_stop = 1;
        pthread_join(thread, NULL);
        return 2;
    }
    port = g_bound;
    printf("ok server on 127.0.0.1:%d\n", port);

    c = ftp_connect("127.0.0.1", port, "test", "wrong", err, sizeof err);
    check(c == NULL && err[0] != '\0', "bad password is rejected");
    if (c) ftp_close(c);

    c = ftp_connect("127.0.0.1", port, "test", "secret", err, sizeof err);
    if (!c) {
        fprintf(stderr, "FAIL connect: %s\n", err);
        g_stop = 1;
        pthread_join(thread, NULL);
        free(blob);
        return 1;
    }
    printf("ok connected\n");

    check(ftp_pwd(c, dst, sizeof dst) == 0 && strcmp(dst, "/") == 0,
          "PWD is /");
    check(ftp_list(c, NULL, &names, &count) == 0 &&
          has_entry(names, count, "hello.txt") &&
          has_entry(names, count, "sub"), "LIST root");
    free_names(names, count);
    names = NULL;
    check(ftp_list(c, "sub", &names, &count) == 0 &&
          has_entry(names, count, "nested.txt"), "LIST subdirectory");
    free_names(names, count);
    names = NULL;

    check(ftp_upload(c, src, "up.bin") == 0, "upload 70 KB");
    snprintf(out, sizeof out, "%s/up.bin", root);
    check(same_file(out, blob, T_BLOB), "uploaded bytes match");
    check(ftp_rename(c, "up.bin", "moved.bin") == 0, "rename");
    check(access(out, F_OK) != 0, "old remote name is gone");
    snprintf(out, sizeof out, "%s/moved.bin", root);
    check(same_file(out, blob, T_BLOB), "renamed bytes match");

    snprintf(dst, sizeof dst, "%s/down.bin", argv[1]);
    check(ftp_download(c, "moved.bin", dst) == 0, "download 70 KB");
    check(same_file(dst, blob, T_BLOB), "downloaded bytes match");
    snprintf(dst, sizeof dst, "%s/hello.copy", argv[1]);
    check(ftp_download(c, "hello.txt", dst) == 0, "download hello.txt");
    check(same_file(dst, (const unsigned char *)hello, sizeof hello - 1),
          "hello bytes match");

    check(ftp_mkdir(c, "newdir") == 0, "mkdir");
    snprintf(out, sizeof out, "%s/newdir", root);
    {
        struct stat st;
        check(stat(out, &st) == 0 && S_ISDIR(st.st_mode),
              "remote directory exists");
    }
    check(ftp_cwd(c, "newdir") == 0, "CWD newdir");
    check(ftp_pwd(c, dst, sizeof dst) == 0 && strcmp(dst, "/newdir") == 0,
          "PWD is /newdir");
    check(ftp_cwd(c, "/") == 0, "CWD /");
    check(ftp_list(c, "newdir", &names, &count) == 0 && count == 0,
          "empty directory listing");
    free_names(names, count);
    names = NULL;

    check(ftp_delete(c, "moved.bin") == 0, "delete");
    snprintf(out, sizeof out, "%s/moved.bin", root);
    check(access(out, F_OK) != 0, "deleted file is gone");

    snprintf(dst, sizeof dst, "%s/missing.out", argv[1]);
    check(ftp_download(c, "missing.txt", dst) == -1, "missing RETR fails");
    check(access(dst, F_OK) != 0, "no partial download left");
    check(ftp_delete(c, "missing.txt") == -1, "missing DELE fails");
    check(ftp_rename(c, "missing.txt", "x") == -1, "missing RNFR fails");
    snprintf(src, sizeof src, "%s/no-such-local", argv[1]);
    check(ftp_upload(c, src, "nope.bin") == -1, "missing local STOR fails");
    check(ftp_cwd(c, "no-such-dir") == -1, "missing CWD fails");
    check(ftp_list(c, "no-such-dir", &names, &count) == -1,
          "missing LIST fails");
    free_names(names, count);
    names = NULL;
    check(ftp_download(c, "../outside.txt", dst) == -1,
          "server rejects traversal");
    check(ftp_upload(c, argv[1], "bad\nname") == -1,
          "control characters are rejected");
    check(ftp_pwd(c, dst, sizeof dst) == 0 && strcmp(dst, "/") == 0,
          "client stays usable after errors");

    g_stop = 1;
    pthread_join(thread, NULL);
    check(ftp_pwd(c, dst, sizeof dst) == -1, "PWD fails after server stop");
    ftp_close(c);
    c = ftp_connect("127.0.0.1", port, "test", "secret", err, sizeof err);
    check(c == NULL && err[0] != '\0', "connect fails after server stop");
    if (c) ftp_close(c);
    free(blob);

    if (g_fail == 0) printf("ok: FTP client tests passed\n");
    else fprintf(stderr, "FAIL: %d FTP client checks failed\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
