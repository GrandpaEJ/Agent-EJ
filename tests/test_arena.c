/* Arena allocator tests: alignment, bulk integrity, dup helpers, marks,
 * block growth/shrink, large blocks, zeroing, NULL safety and TLS. */
#include "arena.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            failures++;                                                  \
        }                                                                \
    } while (0)

static void test_null_safety(void) {
    CHECK(arena_alloc(NULL, 8) == NULL);
    CHECK(arena_calloc(NULL, 2, 2) == NULL);
    CHECK(arena_alloc_aligned(NULL, 8, 8) == NULL);
    CHECK(arena_strdup(NULL, "x") == NULL);
    CHECK(arena_memdup(NULL, "x", 1) == NULL);
    CHECK(arena_mark(NULL) == 0);
    CHECK(arena_used(NULL) == 0);
    CHECK(arena_capacity(NULL) == 0);
    CHECK(arena_blocks(NULL) == 0);
    CHECK(arena_block_size(NULL) == 0);
    arena_reset(NULL, 0);
    arena_free(NULL);
    arena_tls_release(); /* safe before the slot was ever used */

    ej_arena *a = arena_new(0);
    CHECK(a != NULL);
    if (!a)
        return;
    CHECK(arena_strdup(a, NULL) == NULL);
    CHECK(arena_memdup(a, NULL, 4) == NULL);
    CHECK(arena_alloc_aligned(a, 8, 0) == NULL);
    for (size_t align = 3; align <= 48; align += 3) /* non-powers of two */
        CHECK(arena_alloc_aligned(a, 8, align) == NULL);
    arena_free(a);
}

static void test_alignment(void) {
    ej_arena *a = arena_new(0);
    CHECK(a != NULL);
    if (!a)
        return;
    for (size_t n = 1; n <= 2048; n++) {
        void *p = arena_alloc(a, n);
        CHECK(p != NULL);
        CHECK(p != NULL && ((uintptr_t)p & 15u) == 0);
        if (p)
            memset(p, (int)(n & 0xffu), n);
    }
    for (size_t align = 1; align <= 64; align++) {
        void *p = arena_alloc_aligned(a, 17, align);
        if ((align & (align - 1)) == 0) {
            CHECK(p != NULL);
            CHECK(p != NULL && ((uintptr_t)p & (align - 1)) == 0);
        } else {
            CHECK(p == NULL);
        }
    }
    arena_free(a);
}

struct rec { unsigned char *p; size_t n; };

static void test_bulk(void) {
    enum { COUNT = 10000 };
    struct rec *recs = malloc(COUNT * sizeof(*recs));
    CHECK(recs != NULL);
    if (!recs)
        return;
    ej_arena *a = arena_new(4096);
    CHECK(a != NULL);
    if (!a) { free(recs); return; }

    size_t sum = 0;
    for (size_t i = 0; i < COUNT; i++) {
        size_t n = (i * 37u) % 512u + 1u;
        unsigned char tag = (unsigned char)(i * 31u + 7u);
        recs[i].p = arena_alloc(a, n);
        recs[i].n = n;
        CHECK(recs[i].p != NULL);
        CHECK(recs[i].p != NULL && ((uintptr_t)recs[i].p & 15u) == 0);
        if (!recs[i].p) { free(recs); arena_free(a); return; }
        memset(recs[i].p, tag, n);
        sum += n;
    }
    for (size_t i = 0; i < COUNT; i++) {
        unsigned char tag = (unsigned char)(i * 31u + 7u);
        for (size_t j = 0; j < recs[i].n; j++)
            CHECK(recs[i].p[j] == tag);
    }
    CHECK(arena_used(a) >= sum);
    CHECK(arena_capacity(a) >= arena_used(a));
    CHECK(arena_blocks(a) > 1);
    free(recs);
    arena_free(a);
}

static void test_dups(void) {
    ej_arena *a = arena_new(0);
    CHECK(a != NULL);
    if (!a)
        return;
    const char *src = "arena string";
    char *s = arena_strdup(a, src);
    CHECK(s != NULL && s != src && strcmp(s, src) == 0);
    CHECK(arena_strdup(a, "") != NULL);
    static const unsigned char raw[6] = {1, 0, 2, 0, 3, 255};
    void *m = arena_memdup(a, raw, sizeof(raw));
    CHECK(m != NULL && m != (const void *)raw);
    CHECK(m != NULL && memcmp(m, raw, sizeof(raw)) == 0);
    CHECK(arena_memdup(a, raw, 0) != NULL);
    arena_free(a);
}

static void test_marks(void) {
    ej_arena *a = arena_new(0);
    CHECK(a != NULL);
    if (!a)
        return;
    size_t base = arena_mark(a);
    char *first = arena_alloc(a, 64);
    CHECK(first != NULL);
    if (!first) { arena_free(a); return; }
    memset(first, 'A', 64);
    size_t m1 = arena_mark(a);
    char *second = arena_alloc(a, 64);
    CHECK(second != NULL);
    if (!second) { arena_free(a); return; }
    memset(second, 'B', 64);
    CHECK(arena_mark(a) > m1);

    arena_reset(a, m1);
    CHECK(arena_mark(a) == m1);
    CHECK(arena_used(a) == m1);
    CHECK(first[0] == 'A' && first[63] == 'A');
    char *again = arena_alloc(a, 64);
    CHECK(again != NULL && again == second);
    CHECK(again != NULL && again[0] == 'B');

    size_t before = arena_used(a);
    arena_reset(a, before + 4096); /* future mark: ignored */
    CHECK(arena_used(a) == before);

    arena_reset(a, base);
    CHECK(arena_used(a) == 0);
    CHECK(arena_blocks(a) == 1);
    char *first2 = arena_alloc(a, 64);
    CHECK(first2 != NULL && first2 == first);
    CHECK(first2 != NULL && first2[0] == 'A');
    arena_free(a);
}

static void test_blocks_and_large(void) {
    ej_arena *a = arena_new(1024);
    CHECK(a != NULL);
    if (!a)
        return;
    CHECK(arena_blocks(a) == 1);
    CHECK(arena_block_size(a) == 1024);
    CHECK(arena_capacity(a) == 1024);

    unsigned char *big = arena_alloc(a, 1u << 20); /* 1 MiB */
    CHECK(big != NULL);
    CHECK(arena_blocks(a) == 2);
    CHECK(arena_capacity(a) >= (1u << 20));
    if (big) {
        memset(big, 0x5a, 1u << 20);
        CHECK(big[0] == 0x5a);
        CHECK(big[(1u << 20) - 1] == 0x5a);
    }
    size_t mark = arena_mark(a);
    CHECK(arena_alloc(a, 100) != NULL);
    CHECK(arena_blocks(a) == 3);
    arena_reset(a, mark);
    CHECK(arena_blocks(a) == 2);
    arena_reset(a, 0);
    CHECK(arena_blocks(a) == 1);
    CHECK(arena_used(a) == 0);
    CHECK(arena_capacity(a) == 1024);
    arena_free(a);
}

static void test_zero_and_calloc(void) {
    ej_arena *a = arena_new(0);
    CHECK(a != NULL);
    if (!a)
        return;
    void *z1 = arena_alloc(a, 0);
    void *z2 = arena_alloc(a, 0);
    CHECK(z1 != NULL && z2 != NULL && z1 != z2);
    void *z3 = arena_alloc_aligned(a, 0, 64);
    CHECK(z3 != NULL && ((uintptr_t)z3 & 63u) == 0);

    unsigned char *dirty = arena_alloc(a, 4096);
    CHECK(dirty != NULL);
    if (dirty)
        memset(dirty, 0xaa, 4096);
    arena_reset(a, 0);
    unsigned char *zeros = arena_calloc(a, 1024, 4);
    CHECK(zeros != NULL);
    if (zeros)
        for (size_t i = 0; i < 4096; i++)
            CHECK(zeros[i] == 0);
    CHECK(arena_calloc(a, SIZE_MAX, 2) == NULL);
    CHECK(arena_calloc(a, SIZE_MAX / 2, 3) == NULL);
    CHECK(arena_calloc(a, 0, 8) != NULL);
    arena_free(a);
}

static void test_tls(void) {
    ej_arena *t = arena_tls();
    CHECK(t != NULL);
    CHECK(arena_tls() == t);
    CHECK(t != NULL && arena_alloc(t, 32) != NULL);
    arena_tls_release();
    ej_arena *t2 = arena_tls();
    CHECK(t2 != NULL);
    CHECK(t2 != NULL && arena_alloc(t2, 8) != NULL);
    arena_tls_release();
    CHECK(arena_tls() != NULL);
    arena_tls_release();
}

int main(void) {
    test_null_safety();
    test_alignment();
    test_bulk();
    test_dups();
    test_marks();
    test_blocks_and_large();
    test_zero_and_calloc();
    test_tls();
    if (failures) {
        fprintf(stderr, "FAIL: %d arena check(s) failed\n", failures);
        return 1;
    }
    puts("ok: all arena tests passed");
    return 0;
}
