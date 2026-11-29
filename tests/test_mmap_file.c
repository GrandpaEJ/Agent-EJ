/* tests/test_mmap_file.c - exercises the zero-copy ej_map primitive. */
#define _POSIX_C_SOURCE 200809L
#include "mmap_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

static void check(int cond, const char *what) {
    if (cond) {
        printf("ok   - %s\n", what);
    } else {
        fprintf(stderr, "FAIL - %s\n", what);
        failures++;
    }
}

static int join(char *dst, size_t cap, const char *dir, const char *name) {
    int n = snprintf(dst, cap, "%s/%s", dir, name);
    return n > 0 && (size_t)n < cap;
}

static void expect_empty(const ej_map *m, const char *what) {
    check(!m->data && m->size == 0 && m->fd == -1, what);
}

int main(void) {
    static const uint8_t payload[] = {
        0x00, 0x01, 'e', 'j', '_', 'm', 'a', 'p', 0xff, 0x80, '\n', 0x7f
    };
    const char *tmp = getenv("EJ_MAP_TMPDIR");
    if (!tmp || !*tmp) tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";

    char dir[1024];
    if (snprintf(dir, sizeof dir, "%s/ejmap.XXXXXX", tmp) >= (int)sizeof dir)
        return 1;
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }

    char data_path[1100] = "";
    char empty_path[1100] = "";
    char missing_path[1100] = "";
    if (!join(data_path, sizeof data_path, dir, "data.XXXXXX") ||
        !join(empty_path, sizeof empty_path, dir, "empty.XXXXXX") ||
        !join(missing_path, sizeof missing_path, dir, "missing")) {
        fprintf(stderr, "FAIL - temp path too long\n");
        rmdir(dir);
        return 1;
    }

    int fd = mkstemp(data_path);
    check(fd >= 0, "mkstemp data fixture");
    if (fd < 0) goto cleanup;
    check(write(fd, payload, sizeof payload) == (ssize_t)sizeof payload,
          "write data fixture");
    close(fd);

    fd = mkstemp(empty_path);
    check(fd >= 0, "mkstemp empty fixture");
    if (fd < 0) goto cleanup;
    close(fd);

    ej_map m;
    memset(&m, 0xa5, sizeof m);
    errno = 0;
    int rc = ej_map_open(data_path, &m);
    check(rc == 1, "open non-empty returns 1");
    check(m.data != NULL, "mapped data pointer");
    check(m.size == sizeof payload, "mapped size");
    check(m.fd == -1, "descriptor not retained");
    check(m.data && memcmp(m.data, payload, sizeof payload) == 0,
          "mapped contents match");
    check(ej_map_advise_sequential(&m) == 0, "advise sequential");
    check(ej_map_advise_random(&m) == 0, "advise random");
    ej_map_close(&m);
    expect_empty(&m, "close resets map");
    ej_map_close(&m);
    check(1, "double close is safe");

    memset(&m, 0xa5, sizeof m);
    errno = 0;
    rc = ej_map_open(empty_path, &m);
    check(rc == 0, "empty file returns 0");
    expect_empty(&m, "empty map has data=NULL,size=0,fd=-1");
    check(ej_map_advise_sequential(&m) == 0, "advise empty is a no-op");
    ej_map_close(&m);
    expect_empty(&m, "close empty map");

    memset(&m, 0xa5, sizeof m);
    errno = 0;
    rc = ej_map_open(missing_path, &m);
    check(rc == -1 && errno == ENOENT, "missing path -> -1, ENOENT");
    expect_empty(&m, "failed open leaves empty map");

    memset(&m, 0xa5, sizeof m);
    errno = 0;
    rc = ej_map_open(dir, &m);
    check(rc == -1, "directory is rejected");
    check(errno == EINVAL, "directory errno is EINVAL");
    expect_empty(&m, "directory open leaves empty map");

    memset(&m, 0xa5, sizeof m);
    errno = 0;
    check(ej_map_open(NULL, &m) == -1 && errno == EINVAL,
          "NULL path -> -1, EINVAL");
    expect_empty(&m, "NULL path leaves empty map");

    errno = 0;
    check(ej_map_open(data_path, NULL) == -1 && errno == EINVAL,
          "NULL out -> -1, EINVAL");

    ej_map_close(NULL);
    check(1, "close(NULL) is safe");

    ej_map z;
    memset(&z, 0, sizeof z);
    ej_map_close(&z);
    expect_empty(&z, "close zeroed map");

cleanup:
    if (data_path[0]) unlink(data_path);
    if (empty_path[0]) unlink(empty_path);
    rmdir(dir);

    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("all ej_map tests passed\n");
    return 0;
}
