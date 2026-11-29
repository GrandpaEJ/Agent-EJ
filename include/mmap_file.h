#ifndef EJ_MMAP_FILE_H
#define EJ_MMAP_FILE_H

#include <stddef.h>
#include <stdint.h>

/* Read-only, zero-copy view of a whole file.
 *
 * Lifetime: data points into a MAP_PRIVATE mapping owned by the ej_map and is
 * valid until ej_map_close(). ej_map_open() closes the file descriptor before
 * returning, so fd is always -1 here; the mapping keeps the file pages alive
 * on its own. Do not free() data and do not use it after ej_map_close().
 *
 * A zeroed or closed ej_map is a valid empty map: data=NULL, size=0, fd=-1. */
typedef struct {
    uint8_t *data;   /* NULL for empty files */
    size_t   size;
    int      fd;     /* always -1 after ej_map_open()/ej_map_close() */
} ej_map;

/* Maps path read-only with MAP_PRIVATE.  Returns 1 when a non-empty file was
 * mapped, 0 for an empty file (data=NULL, size=0), -1 on error with errno set.
 * Only regular files are accepted (EINVAL otherwise); a NULL path or out is
 * EINVAL.  On every failure *out is left as an empty map. */
int  ej_map_open(const char *path, ej_map *out);

/* Unmaps and resets *m.  Safe on NULL, zeroed and already-closed maps; safe
 * to call twice. */
void ej_map_close(ej_map *m);

/* Page-cache advice for sequential/random scanning.  Best-effort: returns 0
 * when there is nothing to advise (NULL/empty/closed map) or the advice was
 * accepted, -1 with errno set when the kernel refused it.  Callers
 * may ignore the result. */
int  ej_map_advise_sequential(ej_map *m);
int  ej_map_advise_random(ej_map *m);

#endif
