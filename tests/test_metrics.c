/* Standalone tests for the process metrics module.
 * Build: see tests/test_metrics.sh ; returns 0 on success, 1 on failure. */

#include "metrics.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__); \
        return 1; \
    } \
} while (0)

static int has_key(const char *json, const char *key) {
    return strstr(json, key) != NULL;
}

int main(void) {
    ej_metrics m, m2;
    ej_metrics_delta d;
    char json[512];
    int n;

    CHECK(ej_metrics_read(&m) == 0, "ej_metrics_read should succeed");
    CHECK(m.pid == (int)getpid(), "pid should match getpid()");
    CHECK(m.wall_ms > 0, "wall_ms should be positive");
    CHECK(m.peak_rss_kb >= m.rss_kb, "peak RSS should be >= current RSS");
    CHECK(m.vm_kb >= m.rss_kb, "virtual size should be >= RSS");
#ifdef __linux__
    CHECK(m.rss_kb > 0, "rss_kb should be > 0 on Linux");
    CHECK(m.threads > 0, "threads should be > 0 on Linux");
#endif

    n = ej_metrics_format_json(&m, json, sizeof(json));
    CHECK(n > 0, "format_json should report a positive length");
    CHECK((size_t)n < sizeof(json), "JSON should fit the test buffer");
    CHECK(json[0] == '{', "JSON should start with '{'");
    CHECK(json[n - 1] == '}', "JSON should end with '}'");
    CHECK(strlen(json) == (size_t)n, "JSON strlen should equal return value");
    CHECK(has_key(json, "\"pid\":"), "JSON should contain pid");
    CHECK(has_key(json, "\"threads\":"), "JSON should contain threads");
    CHECK(has_key(json, "\"rss_kb\":"), "JSON should contain rss_kb");
    CHECK(has_key(json, "\"peak_rss_kb\":"), "JSON should contain peak_rss_kb");
    CHECK(has_key(json, "\"vm_kb\":"), "JSON should contain vm_kb");
    CHECK(has_key(json, "\"cpu_user_ms\":"), "JSON should contain cpu_user_ms");
    CHECK(has_key(json, "\"cpu_sys_ms\":"), "JSON should contain cpu_sys_ms");
    CHECK(has_key(json, "\"wall_ms\":"), "JSON should contain wall_ms");

    CHECK(ej_metrics_format_json(&m, NULL, 0) == n,
          "NULL/0 buffer should return the needed length");
    {
        char tiny[8];
        int need = ej_metrics_format_json(&m, tiny, sizeof(tiny));
        CHECK(need == n, "truncated call should return the needed length");
        CHECK(strlen(tiny) == sizeof(tiny) - 1, "tiny buffer should be NUL-terminated");
        CHECK(tiny[0] == '{', "tiny buffer should keep the opening brace");
    }
    {
        char one[2];
        CHECK(ej_metrics_format_json(&m, one, 1) == n,
              "cap=1 should return the needed length");
        CHECK(one[0] == '\0', "cap=1 should write only the NUL");
    }

    CHECK(ej_metrics_diff(&m, &m, &d) == 0, "diff of a sample with itself should work");
    CHECK(d.wall_ms == 0 && d.cpu_ms == 0 && d.rss_delta_kb == 0,
          "diff with itself should be all zero");

    CHECK(ej_metrics_read(&m2) == 0, "second read should succeed");
    CHECK(ej_metrics_diff(&m, &m2, &d) == 0, "diff of two reads should work");
    CHECK((long long)d.wall_ms >= 0, "elapsed wall time should be nonnegative");
    CHECK((long long)d.cpu_ms >= 0, "elapsed CPU time should be nonnegative");
    CHECK(d.rss_delta_kb >= -(long long)m.rss_kb, "RSS delta should be bounded");
    CHECK(m2.wall_ms >= m.wall_ms, "wall clock should be monotonic");
    CHECK(d.rss_kb == m2.rss_kb, "delta should carry the ending RSS");
    CHECK(d.peak_rss_kb >= d.rss_kb, "delta peak RSS should be >= ending RSS");

    {
        ej_metrics_scope s;
        ej_metrics_scope_begin(&s);
        CHECK(s.start.pid == (int)getpid(), "scope should capture the start sample");
        ej_metrics_scope_end(&s, &d);
        CHECK(d.wall_ms < 600000, "scope wall delta should be sane");
        CHECK(d.rss_kb > 0, "scope should report an ending RSS");
    }

    /* NULL handling: none of these may crash. */
    CHECK(ej_metrics_read(NULL) == -1, "read(NULL) should fail cleanly");
    {
        char zjson[512];
        CHECK(ej_metrics_format_json(NULL, zjson, sizeof(zjson)) > 0,
              "format_json(NULL) should still produce zeroed JSON");
        CHECK(zjson[0] == '{' && has_key(zjson, "\"pid\":0"),
              "NULL metrics should format as zeros");
    }
    CHECK(ej_metrics_diff(NULL, &m2, &d) == 0,
          "diff with NULL before should use a zero snapshot");
    CHECK(d.wall_ms == m2.wall_ms, "NULL-before diff should span from zero");
    CHECK(ej_metrics_diff(&m, NULL, &d) == -1, "diff with NULL after should fail");
    CHECK(ej_metrics_diff(&m, &m2, NULL) == -1, "diff with NULL out should fail");
    ej_metrics_scope_begin(NULL);
    ej_metrics_scope_end(NULL, &d);
    CHECK(d.wall_ms == 0 && d.rss_kb == 0, "scope_end(NULL) should zero the delta");
    ej_metrics_scope_end(NULL, NULL);

    printf("ok test_metrics pid=%d threads=%d rss=%llu KiB peak=%llu KiB "
           "vm=%llu KiB cpu=%llu/%llu ms wall=%llu ms\n",
           m.pid, m.threads, m.rss_kb, m.peak_rss_kb, m.vm_kb,
           m.cpu_user_ms, m.cpu_sys_ms, m.wall_ms);
    return 0;
}
