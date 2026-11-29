/* Standalone tests for the system-wide sysinfo module.
 * Build/run: tests/test_sysinfo.sh ; returns 0 on success, 1 on failure. */

#include "sysinfo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__); \
        return 1; \
    } \
} while (0)

static int has_key(const char *json, const char *key) {
    return strstr(json, key) != NULL;
}

static int has_bad_float(const char *json) {
    return strstr(json, "nan") || strstr(json, "NaN") || strstr(json, "NAN") ||
           strstr(json, "inf") || strstr(json, "Inf") || strstr(json, "INF");
}

int main(void) {
    ej_sysinfo si;
    ej_cpu_times before, after, core, core2;
    int pct = -1, cores[EJ_SYSINFO_MAX_CPU];
    char json[1024];

    CHECK(sysinfo_read(&si) == 0, "sysinfo_read should succeed on Linux");
    CHECK(si.total_kb > 0, "MemTotal should be present");
    CHECK(si.free_kb <= si.total_kb, "MemFree should not exceed MemTotal");
    CHECK(si.available_kb <= si.total_kb, "MemAvailable should not exceed MemTotal");
    CHECK(si.swap_free_kb <= si.swap_total_kb, "SwapFree should not exceed SwapTotal");
    CHECK(si.cpu_count >= 1 && si.cpu_count <= EJ_SYSINFO_MAX_CPU,
          "cpu_count should be 1..EJ_SYSINFO_MAX_CPU");
    {
        int real = sysinfo_cpu_count();
        int want = real > EJ_SYSINFO_MAX_CPU ? EJ_SYSINFO_MAX_CPU : real;
        CHECK(si.cpu_count == want, "cpu_count should be the capped online count");
    }
    CHECK(si.uptime_s < (1ULL << 63), "uptime_s should be sane/nonnegative");
    CHECK(isfinite(si.load1) && isfinite(si.load5) && isfinite(si.load15),
          "load averages should be finite");
    CHECK(si.load1 >= 0.0 && si.load5 >= 0.0 && si.load15 >= 0.0,
          "load averages should be nonnegative");

    CHECK(sysinfo_cpu_read(&before) == 0, "aggregate cpu read should succeed");
    CHECK(before.total_ms > 0, "aggregate total_ms should be positive");
    CHECK(before.busy_ms <= before.total_ms, "busy_ms should not exceed total_ms");
    CHECK(before.ncpu >= 1, "aggregate ncpu should be positive");
    CHECK(sysinfo_cpu_read_core(0, &core) == 0, "cpu0 read should succeed");
    CHECK(core.ncpu == 1, "single-core sample should report ncpu == 1");
    CHECK(core.total_ms > 0, "cpu0 total_ms should be positive");

    CHECK(sysinfo_cpu_read(NULL) == -1, "cpu_read(NULL) should fail");
    CHECK(sysinfo_cpu_read_core(0, NULL) == -1, "cpu_read_core(..., NULL) should fail");
    CHECK(sysinfo_cpu_read_core(-1, &core) == -1, "negative core should fail");
    CHECK(sysinfo_cpu_read_core(sysinfo_cpu_count(), &core) == -1,
          "missing core should fail");

    {
        struct timespec ts;
        ts.tv_sec = 0;
        ts.tv_nsec = 100L * 1000L * 1000L;
        CHECK(nanosleep(&ts, NULL) == 0, "nanosleep should succeed");
    }
    CHECK(sysinfo_cpu_read(&after) == 0, "second aggregate cpu read should succeed");
    CHECK(sysinfo_cpu_read_core(0, &core2) == 0, "second cpu0 read should succeed");
    CHECK(sysinfo_cpu_percent(&before, &after, &pct) == 0,
          "cpu_percent over a 100ms delta should succeed");
    CHECK(pct >= 0 && pct <= 100, "cpu percentage should be 0..100");

    CHECK(sysinfo_cpu_percent(NULL, &after, &pct) == -1, "NULL before should fail");
    CHECK(sysinfo_cpu_percent(&before, NULL, &pct) == -1, "NULL after should fail");
    CHECK(sysinfo_cpu_percent(&before, &after, NULL) == -1, "NULL out should fail");
    CHECK(sysinfo_cpu_percent(&before, &before, &pct) == -1 && pct == 0,
          "zero total delta should fail and clear out_pct");
    {
        ej_cpu_times a = {0}, b = {0};
        a.total_ms = 100; a.busy_ms = 40;
        b.total_ms = 200; b.busy_ms = 100;
        CHECK(sysinfo_cpu_percent(&a, &b, &pct) == 0 && pct == 60,
              "synthetic 60/100 delta should report 60%");
    }

    CHECK(sysinfo_cpu_cores_percent(&core, &core2, cores, 1) == 1,
          "cores_percent should fill one entry");
    CHECK(cores[0] >= 0 && cores[0] <= 100, "core percentage should be 0..100");
    CHECK(sysinfo_cpu_cores_percent(NULL, &core2, cores, 1) == -1,
          "cores_percent with NULL before should fail");
    CHECK(sysinfo_cpu_cores_percent(&core, &core2, NULL, 1) == -1,
          "cores_percent with NULL out should fail");
    CHECK(sysinfo_cpu_cores_percent(&core, &core2, cores, 0) == 0,
          "cores_percent with max 0 should write nothing");
    {
        ej_cpu_times before_arr[EJ_SYSINFO_MAX_CPU] = {{0}};
        ej_cpu_times after_arr[EJ_SYSINFO_MAX_CPU] = {{0}};
        before_arr[0] = before;
        after_arr[0] = after;
        CHECK(sysinfo_cpu_cores_percent(before_arr, after_arr, cores, 100) ==
                  EJ_SYSINFO_MAX_CPU,
              "cores_percent should cap at EJ_SYSINFO_MAX_CPU");
        CHECK(cores[0] >= 0 && cores[0] <= 100, "first core should be valid");
        CHECK(cores[EJ_SYSINFO_MAX_CPU - 1] == -1, "missing core entries should be -1");
    }

    {
        int n = sysinfo_format_json(&si, &after, json, sizeof(json));
        CHECK(n > 0, "format_json should report a positive length");
        CHECK((size_t)n < sizeof(json), "JSON should fit the test buffer");
        CHECK(strlen(json) == (size_t)n, "JSON strlen should equal return value");
        CHECK(json[0] == '{' && json[n - 1] == '}', "JSON should be an object");
        CHECK(has_key(json, "\"mem_total_kb\":"), "JSON should contain mem_total_kb");
        CHECK(has_key(json, "\"mem_free_kb\":"), "JSON should contain mem_free_kb");
        CHECK(has_key(json, "\"mem_available_kb\":"), "JSON should contain mem_available_kb");
        CHECK(has_key(json, "\"buffers_kb\":"), "JSON should contain buffers_kb");
        CHECK(has_key(json, "\"cached_kb\":"), "JSON should contain cached_kb");
        CHECK(has_key(json, "\"swap_total_kb\":"), "JSON should contain swap_total_kb");
        CHECK(has_key(json, "\"swap_free_kb\":"), "JSON should contain swap_free_kb");
        CHECK(has_key(json, "\"load1\":"), "JSON should contain load1");
        CHECK(has_key(json, "\"load5\":"), "JSON should contain load5");
        CHECK(has_key(json, "\"load15\":"), "JSON should contain load15");
        CHECK(has_key(json, "\"cpu\":{\"user_ms\":"), "JSON should contain cpu.user_ms");
        CHECK(has_key(json, "\"sys_ms\":"), "JSON should contain cpu.sys_ms");
        CHECK(has_key(json, "\"idle_ms\":"), "JSON should contain cpu.idle_ms");
        CHECK(has_key(json, "\"total_ms\":"), "JSON should contain cpu.total_ms");
        CHECK(has_key(json, "\"busy_ms\":"), "JSON should contain cpu.busy_ms");
        CHECK(has_key(json, "\"pct\":"), "JSON should contain cpu.pct");
        CHECK(has_key(json, "\"uptime_s\":"), "JSON should contain uptime_s");
        CHECK(has_key(json, "\"ncpu\":"), "JSON should contain ncpu");
        CHECK(!has_bad_float(json), "JSON must not contain NaN/Inf values");
        CHECK(sysinfo_format_json(&si, &after, NULL, 0) == n,
              "NULL/0 buffer should return the needed length");
        {
            char tiny[8];
            int need = sysinfo_format_json(&si, &after, tiny, sizeof(tiny));
            CHECK(need == n, "truncated call should return the needed length");
            CHECK(strlen(tiny) == sizeof(tiny) - 1, "tiny buffer should be NUL-terminated");
        }
    }
    {
        int n = sysinfo_format_json(NULL, NULL, json, sizeof(json));
        CHECK(n > 0, "format_json(NULL, NULL) should produce zeroed JSON");
        CHECK(has_key(json, "\"mem_total_kb\":0"), "NULL sysinfo should format zeros");
        CHECK(has_key(json, "\"pct\":0"), "NULL cpu should format pct 0");
        CHECK(!has_bad_float(json), "zeroed JSON must not contain NaN/Inf");
    }
    {
        ej_sysinfo bad = si;
        bad.load1 = NAN;
        bad.load5 = INFINITY;
        bad.load15 = -INFINITY;
        CHECK(sysinfo_format_json(&bad, &after, json, sizeof(json)) > 0,
              "non-finite loads should still format");
        CHECK(!has_bad_float(json), "non-finite loads must be sanitized to 0.00");
    }

    CHECK(sysinfo_read(NULL) == -1, "sysinfo_read(NULL) should fail");

    printf("ok test_sysinfo mem_total=%llu KiB ncpu=%d uptime=%llu s "
           "cpu=%llu ms pct=%d%%\n",
           si.total_kb, si.cpu_count, si.uptime_s, after.total_ms, pct);
    return 0;
}
