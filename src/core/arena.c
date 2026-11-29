#include "arena.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define ARENA_DEFAULT_BLOCK (64u * 1024u)
#define ARENA_MIN_ALIGN 16u

/* Blocks form a newest-first singly linked list. `start` is the arena_used()
 * value when the block became current. Starts are non-decreasing; the eager
 * first block and a block created before any allocation both start at 0. */
typedef struct arena_block {
    struct arena_block *next;
    size_t start;
    size_t cap;
    size_t used;
    unsigned char *base; /* 16-byte aligned payload inside this allocation */
} arena_block;

struct ej_arena {
    arena_block *head;
    size_t block_size;
    size_t nblocks;
    size_t capacity;
    size_t used;
};

static int is_pow2(size_t v) {
    return v != 0 && (v & (v - 1)) == 0;
}

/* Byte padding needed to align p up to a power-of-two boundary. */
static size_t pad_for(const void *p, size_t align) {
    uintptr_t v = (uintptr_t)p;
    return (size_t)((align - (v & (align - 1))) & (align - 1));
}

/* One malloc per block; the payload is aligned up inside that allocation so
 * every block has the same 16-byte guarantee regardless of malloc's base. */
static arena_block *block_new(size_t cap) {
    if (cap > SIZE_MAX - sizeof(arena_block) - (ARENA_MIN_ALIGN - 1))
        return NULL;

    arena_block *b = malloc(sizeof(*b) + cap + (ARENA_MIN_ALIGN - 1));
    if (!b)
        return NULL;

    b->next = NULL;
    b->start = 0;
    b->cap = cap;
    b->used = 0;
    uintptr_t data = (uintptr_t)b + sizeof(*b);
    data = (data + (ARENA_MIN_ALIGN - 1)) & ~(uintptr_t)(ARENA_MIN_ALIGN - 1);
    b->base = (unsigned char *)data;
    return b;
}

static void *alloc_inner(ej_arena *a, size_t n, size_t align) {
    if (!a || !is_pow2(align))
        return NULL;
    if (align < ARENA_MIN_ALIGN)
        align = ARENA_MIN_ALIGN;
    if (n == 0)
        n = 1; /* unique, non-NULL pointer for zero-length requests */

    /* Fast path: bump inside the newest block. */
    arena_block *b = a->head;
    if (b) {
        size_t pad = pad_for(b->base + b->used, align);
        size_t free_bytes = b->cap - b->used;
        if (pad <= free_bytes && n <= free_bytes - pad) {
            unsigned char *p = b->base + b->used + pad;
            b->used += pad + n;
            a->used += pad + n;
            return p;
        }
    }

    /* New block. A base aligned to 16 needs at most align - 16 padding. */
    size_t slack = align - ARENA_MIN_ALIGN;
    if (n > SIZE_MAX - slack)
        return NULL;
    size_t need = n + slack;
    if (need > SIZE_MAX - (ARENA_MIN_ALIGN - 1))
        return NULL;
    need = (need + (ARENA_MIN_ALIGN - 1)) & ~(size_t)(ARENA_MIN_ALIGN - 1);
    size_t cap = need < a->block_size ? a->block_size : need;

    b = block_new(cap);
    if (!b)
        return NULL;

    size_t pad = pad_for(b->base, align);
    if (pad > slack || n > cap - pad) {
        free(b);
        return NULL;
    }
    size_t take = pad + n;
    if (a->used > SIZE_MAX - take || a->capacity > SIZE_MAX - cap) {
        free(b);
        return NULL;
    }

    b->start = a->used;
    b->used = take;
    b->next = a->head;
    a->head = b;
    a->nblocks++;
    a->capacity += cap;
    a->used += take;
    return b->base + pad;
}

ej_arena *arena_new(size_t block_size) {
    if (block_size == 0)
        block_size = ARENA_DEFAULT_BLOCK;

    ej_arena *a = malloc(sizeof(*a));
    if (!a)
        return NULL;

    a->head = block_new(block_size);
    if (!a->head) {
        free(a);
        return NULL;
    }
    a->head->start = 0;
    a->block_size = block_size;
    a->nblocks = 1;
    a->capacity = block_size;
    a->used = 0;
    return a;
}

void arena_free(ej_arena *a) {
    if (!a)
        return;
    arena_block *b = a->head;
    while (b) {
        arena_block *next = b->next;
        free(b);
        b = next;
    }
    free(a);
}

void *arena_alloc(ej_arena *a, size_t n) {
    return alloc_inner(a, n, ARENA_MIN_ALIGN);
}

void *arena_calloc(ej_arena *a, size_t n, size_t sz) {
    if (!a)
        return NULL;
    if (sz != 0 && n > SIZE_MAX / sz)
        return NULL;
    size_t total = n * sz;
    void *p = alloc_inner(a, total, ARENA_MIN_ALIGN);
    if (p)
        memset(p, 0, total);
    return p;
}

void *arena_alloc_aligned(ej_arena *a, size_t n, size_t align) {
    return alloc_inner(a, n, align);
}

char *arena_strdup(ej_arena *a, const char *s) {
    if (!a || !s)
        return NULL;
    size_t len = strlen(s);
    if (len == SIZE_MAX)
        return NULL;
    char *p = alloc_inner(a, len + 1, ARENA_MIN_ALIGN);
    if (!p)
        return NULL;
    memcpy(p, s, len + 1);
    return p;
}

void *arena_memdup(ej_arena *a, const void *p, size_t n) {
    if (!a || !p)
        return NULL;
    void *q = alloc_inner(a, n, ARENA_MIN_ALIGN);
    if (!q)
        return NULL;
    if (n)
        memcpy(q, p, n);
    return q;
}

size_t arena_mark(const ej_arena *a) {
    return a ? a->used : 0;
}

void arena_reset(ej_arena *a, size_t mark) {
    if (!a || mark >= a->used)
        return;

    /* Newest blocks are at the head. Blocks starting at or after the mark
     * were created after it, so free them; always keep the oldest block. */
    while (a->head && a->head->next && a->head->start >= mark) {
        arena_block *victim = a->head;
        a->head = victim->next;
        a->capacity -= victim->cap;
        a->nblocks--;
        free(victim);
    }

    if (a->head) {
        a->head->used = mark >= a->head->start ? mark - a->head->start : 0;
    }
    a->used = mark;
}

size_t arena_used(const ej_arena *a) {
    return a ? a->used : 0;
}

size_t arena_capacity(const ej_arena *a) {
    return a ? a->capacity : 0;
}

size_t arena_blocks(const ej_arena *a) {
    return a ? a->nblocks : 0;
}

size_t arena_block_size(const ej_arena *a) {
    return a ? a->block_size : 0;
}

/* Deliberate thread-local state: one lazily created arena per thread. */
static _Thread_local ej_arena *tls_arena;

ej_arena *arena_tls(void) {
    if (!tls_arena)
        tls_arena = arena_new(0);
    return tls_arena;
}

void arena_tls_release(void) {
    arena_free(tls_arena);
    tls_arena = NULL;
}
