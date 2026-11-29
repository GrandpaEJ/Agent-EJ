/*
 * test_ftp.c - tiny launcher for tests/test_ftp.sh.
 *
 * Usage: test_ftp ROOT PORT USER PASS READ_ONLY
 *   PORT 0 asks the server for an ephemeral port; the first stdout line is
 *   "PORT <n>" once the listener is ready (the test reads it).  USER/PASS "-"
 *   means anonymous/NULL.  SIGTERM/SIGINT/SIGHUP set the server's stop flag.
 */
#define _POSIX_C_SOURCE 200809L

#include "ftp_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static volatile int g_stop;
static volatile int g_bound;
static ftp_config g_cfg;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void *server_thread(void *unused)
{
    (void)unused;
    return (void *)(intptr_t)ftp_serve_for(&g_cfg, 0, &g_bound, NULL);
}

static int probe_selftest(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    socklen_t sl = sizeof a;
    int port, busy, free_ok, ok;

    if (fd < 0) return 0;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = 0;
    ok = bind(fd, (struct sockaddr *)&a, sizeof a) == 0 &&
         getsockname(fd, (struct sockaddr *)&a, &sl) == 0;
    port = ok ? ntohs(a.sin_port) : 0;
    busy = ok ? ftp_probe(port) : -1;
    close(fd);
    free_ok = ok ? ftp_probe(port) : -1;
    return ok && busy == 0 && free_ok == 1;
}

int main(int argc, char **argv)
{
    struct sigaction sa;
    pthread_t thread;
    void *ret = NULL;
    int i;

    if (argc != 6) {
        fprintf(stderr, "usage: %s ROOT PORT USER PASS READ_ONLY\n", argv[0]);
        return 2;
    }
    if (!probe_selftest()) {
        fprintf(stderr, "ftp_probe selftest failed\n");
        return 3;
    }

    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.root = argv[1];
    g_cfg.port = atoi(argv[2]);
    g_cfg.user = strcmp(argv[3], "-") == 0 ? NULL : argv[3];
    g_cfg.pass = strcmp(argv[4], "-") == 0 ? NULL : argv[4];
    g_cfg.read_only = atoi(argv[5]) != 0;
    g_cfg.max_clients = 4;
    g_cfg.stop = &g_stop;

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, NULL) != 0 ||
        sigaction(SIGINT, &sa, NULL) != 0 ||
        sigaction(SIGHUP, &sa, NULL) != 0) {
        perror("sigaction");
        return 4;
    }
    if (pthread_create(&thread, NULL, server_thread, NULL) != 0) {
        perror("pthread_create");
        return 5;
    }
    for (i = 0; i < 500 && !g_bound; i++) {
        struct timespec ts;
        ts.tv_sec = 0;
        ts.tv_nsec = 10000000L;
        nanosleep(&ts, NULL);
    }
    if (!g_bound) {
        fprintf(stderr, "server did not bind\n");
        g_stop = 1;
        pthread_join(thread, &ret);
        return 6;
    }
    printf("PORT %d\n", g_bound);
    fflush(stdout);
    while (!g_stop) {
        struct timespec ts;
        ts.tv_sec = 0;
        ts.tv_nsec = 20000000L;
        nanosleep(&ts, NULL);
    }
    pthread_join(thread, &ret);
    return (int)(intptr_t)ret == 0 ? 0 : 7;
}
