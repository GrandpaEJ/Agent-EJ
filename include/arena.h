#ifndef ARENA_H
#define ARENA_H

#include <stddef.h>

/*
 * ej_arena - a small bump allocator for short-lived, bulk allocations.
 *
 * Ownership and lifetime:
 *   - arena_new() returns a handle owned by the caller. Release it with
 *     arena_free(); that frees every block and the handle itself.
 *   - Blocks belong to the arena. Individual pointers returned by arena_*()
 *     are borrowed: they stay valid until arena_free(), or until a reset to a
 *     mark taken before the allocation. There is no per-allocation free.
 *   - arena_reset(a, mark) rewinds the arena to a mark from arena_mark().
 *     Blocks created after the mark are freed and the block active at the
 *     mark is reused; pointers handed out after the mark become invalid.
 *     Marks are byte offsets owned by one arena: a mark greater than the
 *     current arena_used() is ignored, and a mark must not be passed to a
 *     different arena. Resetting to an older mark makes newer marks stale
 *     (they remain memory-safe but follow the new byte timeline).
 *   - The thread-local arena from arena_tls() is owned by that thread. The
 *     caller must call arena_tls_release() when finished; there is no
 *     automatic destructor.
 *
 * All functions accept NULL arenas safely: they return NULL or 0 as noted.
 */

typedef struct ej_arena ej_arena;

/* Create an arena. block_size 0 selects the 64 KiB default. Returns NULL on
 * allocation failure. The first block is allocated eagerly. */
ej_arena *arena_new(size_t block_size);

/* Free every block and the handle. Safe with NULL. */
void arena_free(ej_arena *a);

/* Allocate n bytes, aligned to 16 bytes. Returns NULL on OOM. A zero-length
 * request returns a unique, non-NULL pointer (one byte is reserved) so callers
 * can distinguish success from OOM; NULL is returned only on failure. */
void *arena_alloc(ej_arena *a, size_t n);

/* Allocate n * sz zeroed bytes. Checks multiplication overflow and returns
 * NULL on OOM or overflow. Zero-size results follow arena_alloc() semantics. */
void *arena_calloc(ej_arena *a, size_t n, size_t sz);

/* Allocate n bytes aligned to align, which must be a power of two. Alignment
 * below 16 is satisfied by the arena's 16-byte guarantee. Returns NULL for a
 * NULL arena, a non-power-of-two align (including 0), OOM, or overflow. */
void *arena_alloc_aligned(ej_arena *a, size_t n, size_t align);

/* Copy the NUL-terminated string s (including its terminator) into the arena.
 * Returns NULL if a or s is NULL, or on OOM. */
char *arena_strdup(ej_arena *a, const char *s);

/* Copy n bytes from p into the arena. Returns NULL if a or p is NULL, or on
 * OOM. n == 0 returns a unique non-NULL pointer, like arena_alloc(a, 0). */
void *arena_memdup(ej_arena *a, const void *p, size_t n);

/* Opaque rewind cookie for arena_reset(); 0 for a NULL arena. */
size_t arena_mark(const ej_arena *a);

/* Rewind to mark, freeing blocks added after it and reusing the block that
 * was active. mark > arena_used() is ignored (clamped to the current state). */
void arena_reset(ej_arena *a, size_t mark);

/* Bytes handed out so far, including alignment padding. 0 for NULL. */
size_t arena_used(const ej_arena *a);

/* Total payload capacity allocated across all live blocks. 0 for NULL. */
size_t arena_capacity(const ej_arena *a);

/* Number of live blocks (the arena starts with one). 0 for NULL. */
size_t arena_blocks(const ej_arena *a);

/* Configured block size, i.e. the value passed to arena_new() after the
 * 0 -> 64 KiB default is applied. 0 for NULL. */
size_t arena_block_size(const ej_arena *a);

/* Lazily create a 64 KiB arena owned by the calling thread. Returns NULL on
 * OOM. Repeated calls in one thread return the same handle. */
ej_arena *arena_tls(void);

/* Free the calling thread's arena and reset the slot to NULL. Safe to call
 * repeatedly, including when no thread-local arena was ever created. */
void arena_tls_release(void);

#endif /* ARENA_H */
