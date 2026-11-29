#define _POSIX_C_SOURCE 200809L
#include "mmap_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

int ej_map_open(const char *path, ej_map *out) {
    if (!out) { errno = EINVAL; return -1; }
    out->data = NULL;
    out->size = 0;
    out->fd = -1;
    if (!path) { errno = EINVAL; return -1; }

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;

    struct stat st;
    if (fstat(fd, &st) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    if (st.st_size < 0 || (uintmax_t)st.st_size > (uintmax_t)SIZE_MAX) {
        close(fd);
        errno = EOVERFLOW;
        return -1;
    }

    size_t size = (size_t)st.st_size;
    if (size == 0) {
        close(fd);
        return 0;  /* an empty file maps to an empty ej_map */
    }

    void *p = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (p == MAP_FAILED) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }

    /* The mapping keeps the pages alive; do not pin an fd for its lifetime. */
    close(fd);
    out->data = (uint8_t *)p;
    out->size = size;
    return 1;
}

void ej_map_close(ej_map *m) {
    if (!m) return;
    if (m->data && m->size > 0) munmap(m->data, m->size);
    m->data = NULL;
    m->size = 0;
    m->fd = -1;
}

static int advise(ej_map *m, int advice) {
    if (!m || !m->data || m->size == 0) return 0;  /* nothing to advise */
    int rc = posix_madvise(m->data, m->size, advice);
    if (rc == 0) return 0;
    errno = rc;  /* posix_madvise returns the error number */
    return -1;
}

int ej_map_advise_sequential(ej_map *m) {
    return advise(m, POSIX_MADV_SEQUENTIAL);
}

int ej_map_advise_random(ej_map *m) {
    return advise(m, POSIX_MADV_RANDOM);
}
