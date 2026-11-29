/* procman core and tool tests: list/get/kill, stat edge cases, JSON contract. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "procman.h"

#ifdef TEST_TOOLS
#include "tools_internal.h"
char *execute_proc_list(cJSON *args);
char *execute_proc_info(cJSON *args);
char *execute_proc_kill(cJSON *args);
#endif

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures;

#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            failures++;                                                  \
        }                                                                \
    } while (0)

static void nap_ms(long ms) {
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

#ifdef TEST_TOOLS
static int wait_pid(int pid, proc_info *out) {
    for (int i = 0; i < 300; i++) {
        if (procman_get(pid, out) == 0) return 0;
        nap_ms(10);
    }
    return -1;
}
#endif

static pid_t spawn_sleep(void) {
    pid_t child = fork();
    if (child == 0) { execlp("sleep", "sleep", "30", (char *)NULL); _exit(127); }
    return child;
}

static void test_parse_stat(void) {
    proc_info p;
    const char *line =
        "4321 (a b) c) S 1 4321 4321 0 -1 4194560 100 0 0 0 25 10 0 0 "
        "20 0 1 0 0 123456 500 0 18446744073709551615 0 0 0 0 0 0 0 0 0";
    CHECK(procman_parse_stat(line, &p) == 0);
    CHECK(p.pid == 4321 && p.ppid == 1 && p.state == 'S'); CHECK(strcmp(p.name, "a b) c") == 0);
    CHECK(p.uid == -1 && p.cmdline[0] == '\0'); CHECK(p.vsz_kb == 123456 / 1024);
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) hz = 100;
    CHECK(p.cpu_ms == (unsigned long long)(25 + 10) * 1000 / (unsigned long long)hz);
    long page_kb = sysconf(_SC_PAGESIZE) / 1024;
    if (page_kb <= 0) page_kb = 4;
    CHECK(p.rss_kb == 500ULL * (unsigned long long)page_kb);

    CHECK(procman_parse_stat("123 (x) S", &p) == -1 && procman_parse_stat("bad (x) S 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21", &p) == -1);
    CHECK(procman_parse_stat("1 (x) S 0 1 1 0 0 0 0 0 0 0 1 2 0 0 20 0 1 0 BAD 0 0 0 0 0", &p) == -1);
    CHECK(procman_parse_stat("12 no parens", &p) == -1);
    CHECK(procman_parse_stat(NULL, &p) == -1 && procman_parse_stat("1 (x) S", NULL) == -1);
}

static void test_list(void) {
    proc_info top[16];
    int ntop = -1;
    CHECK(procman_list(top, 16, &ntop) == 0);
    CHECK(ntop > 0 && ntop <= 16);
    for (int i = 0; i < ntop; i++) {
        CHECK(top[i].pid > 0);
        if (i) CHECK(top[i - 1].rss_kb >= top[i].rss_kb);
    }

    int cap = 4096; proc_info *all = malloc((size_t)cap * sizeof(*all));
    CHECK(all != NULL);
    if (!all) return;
    int n = 0; CHECK(procman_list(all, cap, &n) == 0);
    CHECK(n > 0 && n <= cap);
    int found = 0;
    for (int i = 0; i < n; i++) {
        CHECK(all[i].pid > 0);
        if (i) CHECK(all[i - 1].rss_kb >= all[i].rss_kb);
        if (all[i].pid == (int)getpid()) found = 1;
    }
    CHECK(found); CHECK(procman_count() > 0);
    CHECK(procman_scan(NULL, NULL) == 0);
    CHECK(procman_list(NULL, 4, &n) == -1);
    CHECK(procman_list(all, 0, &n) == -1 && n == 0);
    free(all);
}

static void test_get(void) {
    proc_info self;
    memset(&self, 0, sizeof(self));
    CHECK(procman_get((int)getpid(), &self) == 0);
    CHECK(self.pid == (int)getpid());
    CHECK(self.uid == (int)getuid() || self.uid == (int)geteuid());
    CHECK(self.ppid >= 0 && self.name[0] != '\0' && self.cmdline[0] != '\0');
    CHECK(self.vsz_kb > 0);
    CHECK((self.state >= 'A' && self.state <= 'Z') ||
          (self.state >= 'a' && self.state <= 'z'));

    errno = 0; CHECK(procman_get(-1, &self) == -1 && errno == EINVAL);
    errno = 0; CHECK(procman_get((int)getpid(), NULL) == -1 && errno == EINVAL);
    CHECK(procman_get(999999999, &self) == -1);
}

static void test_kill(void) {
    errno = 0; CHECK(procman_kill((int)getpid(), SIGTERM) == -1 && errno == EPERM);
    errno = 0; CHECK(procman_kill(1, 0) == -1 && errno == EINVAL);
    CHECK(procman_kill(0, SIGTERM) == -1);
    CHECK(procman_kill(-1, SIGTERM) == -1);
    CHECK(procman_kill((int)getpid(), -1) == -1);

    pid_t child = spawn_sleep();
    CHECK(child > 0);
    if (child <= 0) return;
    proc_info p;
    int visible = -1;
    for (int i = 0; i < 300; i++) {
        if (procman_get(child, &p) == 0 &&
            (strstr(p.name, "sleep") || strstr(p.cmdline, "sleep"))) {
            visible = 0;
            break;
        }
        nap_ms(10);
    }
    CHECK(visible == 0);
    int rc = procman_kill(child, SIGTERM);
    CHECK(rc == 0);
    if (rc != 0) kill(child, SIGKILL);
    int status = 0;
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == (rc == 0 ? SIGTERM : SIGKILL));
}

#ifdef TEST_TOOLS
static double jnum(cJSON *o, const char *key) {
    cJSON *v = cJSON_GetObjectItem(o, key);
    return v && cJSON_IsNumber(v) ? v->valuedouble : -1;
}

static cJSON *tool_call(char *(*fn)(cJSON *), cJSON *args) {
    char *s = fn(args);
    CHECK(s != NULL);
    cJSON *o = s ? cJSON_Parse(s) : NULL;
    CHECK(o != NULL);
    free(s);
    return o;
}

static void test_tool_list(void) {
    cJSON *o = tool_call(execute_proc_list, NULL);
    CHECK(o && jnum(o, "status") == 0 && jnum(o, "count") > 0);
    cJSON *arr = o ? cJSON_GetObjectItem(o, "processes") : NULL;
    CHECK(cJSON_IsArray(arr) && cJSON_GetArraySize(arr) > 0);
    double prev = 1e300;
    for (int i = 0; i < cJSON_GetArraySize(arr); i++) {
        cJSON *e = cJSON_GetArrayItem(arr, i);
        CHECK(jnum(e, "pid") > 0 && jnum(e, "state_code") > 0);
        CHECK(jnum(e, "rss_kb") <= prev);
        prev = jnum(e, "rss_kb");
    }
    cJSON_Delete(o);

    cJSON *args = cJSON_CreateObject(); CHECK(args != NULL);
    cJSON_AddStringToObject(args, "sort", "pid");
    cJSON_AddNumberToObject(args, "limit", 5);
    o = tool_call(execute_proc_list, args);
    cJSON_Delete(args);
    CHECK(o && jnum(o, "status") == 0 && jnum(o, "count") <= 5);
    arr = o ? cJSON_GetObjectItem(o, "processes") : NULL;
    prev = 0;
    for (int i = 0; i < cJSON_GetArraySize(arr); i++) {
        CHECK(jnum(cJSON_GetArrayItem(arr, i), "pid") > prev);
        prev = jnum(cJSON_GetArrayItem(arr, i), "pid");
    }
    cJSON_Delete(o);

    args = cJSON_CreateObject();
    CHECK(args != NULL);
    cJSON_AddStringToObject(args, "sort", "bogus");
    o = tool_call(execute_proc_list, args);
    cJSON_Delete(args);
    CHECK(o && jnum(o, "status") == 1);
    cJSON_Delete(o);
}

static void test_tool_filter_info(void) {
    proc_info self;
    CHECK(procman_get((int)getpid(), &self) == 0);
    cJSON *args = cJSON_CreateObject(); CHECK(args != NULL);
    cJSON_AddStringToObject(args, "filter", self.name);
    cJSON_AddNumberToObject(args, "limit", 1000);
    cJSON *o = tool_call(execute_proc_list, args);
    cJSON_Delete(args);
    CHECK(o && jnum(o, "status") == 0);
    cJSON *arr = o ? cJSON_GetObjectItem(o, "processes") : NULL;
    int found = 0;
    for (int i = 0; i < cJSON_GetArraySize(arr); i++)
        if (jnum(cJSON_GetArrayItem(arr, i), "pid") == (double)getpid()) found = 1;
    CHECK(found);
    cJSON_Delete(o);

    args = cJSON_CreateObject();
    CHECK(args != NULL);
    cJSON_AddNumberToObject(args, "pid", (double)getpid());
    o = tool_call(execute_proc_info, args);
    CHECK(o && jnum(o, "status") == 0 && jnum(o, "pid") == (double)getpid());
    cJSON_Delete(o);
    cJSON_Delete(args);

    o = tool_call(execute_proc_info, NULL);
    CHECK(o && jnum(o, "status") == 1);
    cJSON_Delete(o);
}

static void test_tool_kill(void) {
    cJSON *args = cJSON_CreateObject(); CHECK(args != NULL);
    cJSON_AddNumberToObject(args, "pid", (double)getpid());
    cJSON_AddBoolToObject(args, "force", 1);
    cJSON *o = tool_call(execute_proc_kill, args);
    CHECK(o && jnum(o, "status") == 1);
    cJSON_Delete(o);
    cJSON_Delete(args);

    args = cJSON_CreateObject();
    CHECK(args != NULL);
    cJSON_AddNumberToObject(args, "pid", 1);
    cJSON_AddNumberToObject(args, "signal", 0);
    o = tool_call(execute_proc_kill, args);
    CHECK(o && jnum(o, "status") == 1);
    cJSON_Delete(o);
    cJSON_Delete(args);

    pid_t child = spawn_sleep();
    CHECK(child > 0);
    if (child <= 0) return;
    proc_info p;
    CHECK(wait_pid(child, &p) == 0);
    args = cJSON_CreateObject();
    CHECK(args != NULL);
    cJSON_AddNumberToObject(args, "pid", (double)child);
    o = tool_call(execute_proc_kill, args);
    cJSON_Delete(args);
    CHECK(o && jnum(o, "status") == 0 && jnum(o, "signal") == SIGTERM);
    int ok = o && jnum(o, "status") == 0;
    cJSON_Delete(o);
    if (!ok) kill(child, SIGKILL);
    int status = 0; waitpid(child, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == (ok ? SIGTERM : SIGKILL));
}
#endif

int main(void) {
    test_parse_stat(); test_list(); test_get(); test_kill();
#ifdef TEST_TOOLS
    test_tool_list(); test_tool_filter_info(); test_tool_kill();
#endif
    if (failures) {
        fprintf(stderr, "%d procman test(s) failed\n", failures);
        return 1;
    }
    printf("ok procman\n");
    return 0;
}
