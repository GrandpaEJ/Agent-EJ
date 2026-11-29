/* Tests for native DEX analysis.  Usage:
 *   test_dex_analysis [classes.dex [changed.dex]]
 * Without a fixture it still exercises parser rejection on hostile bytes. */
#include "dex_analysis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(x) do { \
    if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } \
} while (0)

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *p = malloc((size_t)sz);
    if (!p) { fclose(f); return NULL; }
    size_t got = fread(p, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(p); return NULL; }
    *n = got;
    return p;
}

static void malformed(void) {
    uint8_t g[512];
    for (size_t i = 0; i < sizeof(g); i++) g[i] = (uint8_t)(i * 37u + 11u);
    dex_stats_t st;
    CHECK(dex_stats(g, sizeof(g), &st) == -1);
    CHECK(dex_stats(NULL, 0, &st) == -1);
    CHECK(dex_stats_json(g, sizeof(g)) == NULL);
    dex_refs *r = dex_refs_open(g, sizeof(g));
    CHECK(r == NULL);
    dex_refs_close(r);
    CHECK(dex_diff_json(g, sizeof(g), g, sizeof(g)) == NULL);
    uint8_t h[0x70];
    memset(h, 0, sizeof(h));
    memcpy(h, "dex\n035", 8);
    CHECK(dex_stats(h, sizeof(h), &st) == -1);
}

static void truncated(const uint8_t *d, size_t n) {
    for (size_t k = 0; k < n; k += 7) {
        uint8_t *t = malloc(k ? k : 1);
        if (!t) return;
        if (k) memcpy(t, d, k);
        dex_stats_t st;
        dex_stats(t, k, &st);
        dex_refs *r = dex_refs_open(t, k);
        if (r) {
            uint32_t c;
            char *j = dex_refs_find_methods(r, "a", 5);
            free(j);
            dex_refs_method_callers(r, "a", &c);
            dex_refs_close(r);
        }
        char *diff = dex_diff_json(t, k, t, k);
        free(diff);
        free(t);
    }
}

static void mutated(const uint8_t *d, size_t n) {
    for (size_t k = 0; k < n && k < 300; k += 3) {
        uint8_t *t = malloc(n);
        if (!t) return;
        memcpy(t, d, n);
        t[k] ^= 0x5a;
        dex_stats_t st;
        dex_stats(t, n, &st);
        dex_refs *r = dex_refs_open(t, n);
        if (r) {
            uint32_t c;
            char *j = dex_refs_find_methods(r, "a", 5);
            free(j);
            dex_refs_method_callers(r, "a", &c);
            dex_refs_close(r);
        }
        char *diff = dex_diff_json(t, n, t, n);
        free(diff);
        free(t);
    }
}

static void real(const uint8_t *d, size_t n, const uint8_t *changed, size_t cn) {
    dex_stats_t st;
    CHECK(dex_stats(d, n, &st) == 0);
    CHECK(st.classes == 1);
    CHECK(st.methods >= 3);
    CHECK(st.fields >= 1);
    CHECK(st.code_items >= 3);
    CHECK(st.instructions > 0);
    CHECK(st.refs_method >= 2);
    CHECK(st.largest_class_methods >= 3);
    CHECK(strcmp(st.largest_class, "Lcom/example/Foo;") == 0);
    CHECK(st.native_methods == 0 && st.abstract_methods == 0);

    char *j = dex_stats_json(d, n);
    CHECK(j && strstr(j, "\"classes\":1"));
    CHECK(j && strstr(j, "\"largest_class\":\"Lcom/example/Foo;\""));
    free(j);

    dex_refs *r = dex_refs_open(d, n);
    CHECK(r != NULL);
    if (!r) return;
    uint32_t count = 0;
    CHECK(dex_refs_method_callers(r, "Lcom/example/Foo;->add(II)I", &count) == 0);
    CHECK(count == 1);
    CHECK(dex_refs_method_callers(r, "add(II)I", &count) == 0);
    CHECK(count == 1);
    CHECK(dex_refs_method_callers(r, "Lcom/example/Foo;->nope()V", &count) == 0);
    CHECK(count == 0);

    char *callers = dex_refs_callers_json(r, "Lcom/example/Foo;->add(II)I", 10);
    CHECK(callers && strstr(callers, "Lcom/example/Foo;->caller()V"));
    CHECK(callers && callers[0] == '[');
    free(callers);
    char *none = dex_refs_callers_json(r, "Lcom/example/Foo;->nope()V", 10);
    CHECK(none && strcmp(none, "[]") == 0);
    free(none);
    char *found = dex_refs_find_methods(r, "caller", 10);
    CHECK(found && strstr(found, "caller()V"));
    free(found);
    char *callees = dex_refs_callees_json(r, "Lcom/example/Foo;", 50);
    CHECK(callees && strstr(callees, "Lcom/example/Foo;->add(II)I"));
    CHECK(callees && strstr(callees, "\"method\":"));
    free(callees);
    char *missing = dex_refs_callees_json(r, "Lcom/nope/Missing;", 50);
    CHECK(missing && strcmp(missing, "[]") == 0);
    free(missing);
    dex_refs_close(r);

    char *same = dex_diff_json(d, n, d, n);
    CHECK(same && strstr(same, "\"changed\":0"));
    CHECK(same && strstr(same, "\"classes\":{\"added\":0"));
    free(same);

    if (changed && cn) {
        char *diff = dex_diff_json(d, n, changed, cn);
        CHECK(diff != NULL);
        if (diff) {
            CHECK(strstr(diff, "\"changed\":1"));
            CHECK(strstr(diff, "\"methods\":{\"added\":1"));
            CHECK(strstr(diff, "\"fields\":{\"added\":1"));
            CHECK(strstr(diff, "\"removed\":1"));
            CHECK(strstr(diff, "Lcom/example/Foo;->sub(II)I"));
        }
        free(diff);
    }
}

int main(int argc, char **argv) {
    malformed();
    size_t n = 0, cn = 0;
    uint8_t *d = argc > 1 ? slurp(argv[1], &n) : NULL;
    uint8_t *c = argc > 2 ? slurp(argv[2], &cn) : NULL;
    if (d) {
        truncated(d, n);
        mutated(d, n);
        real(d, n, c, cn);
    } else {
        fprintf(stderr, "note: no DEX fixture; malformed-input tests only\n");
    }
    free(d);
    free(c);
    if (fails) { fprintf(stderr, "%d check(s) failed\n", fails); return 1; }
    printf("dex_analysis: all checks passed\n");
    return 0;
}
