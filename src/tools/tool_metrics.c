/* Per-call resource metric logging for tools_execute().
 *
 * EJ_METRICS set to any non-empty value other than "0" writes one JSON line
 * (event "tool_metrics") to agent-ej.log:
 *   {"tool":"run_command","wall_ms":1,"cpu_ms":0,"rss_kb":1234,
 *    "peak_rss_kb":1500,"rss_delta_kb":0}
 * The tool name is sanitised to printable ASCII; quotes and backslashes are
 * replaced so the details string stays valid when the logger escapes it. */
#include "metrics.h"
#include "logger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tools_log_tool_metrics(const char *name, const ej_metrics_delta *d)
{
    const char *env = getenv("EJ_METRICS");
    if (!env || !env[0] || strcmp(env, "0") == 0 || !d) return;

    char tool[64], details[320];
    size_t ti = 0;
    if (name) {
        for (; name[ti] && ti + 1 < sizeof(tool); ti++) {
            unsigned char c = (unsigned char)name[ti];
            tool[ti] = (c > 0x20 && c < 0x7f && c != '"' && c != '\\')
                           ? (char)c : '_';
        }
    }
    tool[ti] = '\0';
    snprintf(details, sizeof(details),
             "{\"tool\":\"%s\",\"wall_ms\":%llu,\"cpu_ms\":%llu,"
             "\"rss_kb\":%llu,\"peak_rss_kb\":%llu,\"rss_delta_kb\":%lld}",
             tool, d->wall_ms, d->cpu_ms, d->rss_kb, d->peak_rss_kb,
             d->rss_delta_kb);
    log_info("tool_metrics", details);
}
