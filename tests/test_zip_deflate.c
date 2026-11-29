// Test deflated ZIP entries through the raw inflater and the public API.
// Built and run by tests/test_zip_deflate.sh; argv[1] is an optional scratch
// directory (default /tmp) that should already contain test_deflate.zip.
#include "formats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

// Declare inflate directly for testing.
void *zip_inflate(const uint8_t *in, size_t in_len, size_t *out_size);

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "/tmp";
    char zip_path[4096], comp_path[4096];
    if (snprintf(zip_path, sizeof(zip_path), "%s/test_deflate.zip", dir) >=
            (int)sizeof(zip_path) ||
        snprintf(comp_path, sizeof(comp_path), "%s/compressed.bin", dir) >=
            (int)sizeof(comp_path)) {
        fprintf(stderr, "FAIL: scratch path too long\n");
        return 1;
    }

    int fd = open(zip_path, O_RDONLY);
    if (fd < 0) { perror(zip_path); return 1; }
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size < 22) {
        fprintf(stderr, "FAIL: %s is not a ZIP file\n", zip_path);
        close(fd);
        return 1;
    }
    uint8_t *data = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (data == MAP_FAILED) { perror("mmap"); return 1; }

    int rc = 1;
    void *result = NULL;
    zip_archive *za = NULL;

    // Find the EOCD and parse the first central-directory entry.  Sizes and
    // the method are taken from the central directory (a streaming writer may
    // leave zero sizes in the local header behind a data descriptor).
    size_t eocd = 0;
    int found = 0;
    for (size_t i = (size_t)st.st_size - 22; ; i--) {
        if (rd32(data + i) == 0x06054b50) { eocd = i; found = 1; break; }
        if (i == 0) break;
    }
    if (!found) {
        fprintf(stderr, "FAIL: EOCD not found\n");
        goto done;
    }
    uint32_t cd_off = rd32(data + eocd + 16);
    if ((size_t)cd_off + 46 > (size_t)st.st_size ||
        rd32(data + cd_off) != 0x02014b50) {
        fprintf(stderr, "FAIL: central directory entry not found\n");
        goto done;
    }
    uint16_t method = rd16(data + cd_off + 10);
    uint32_t comp_size = rd32(data + cd_off + 20);
    uint32_t uncomp_size = rd32(data + cd_off + 24);
    uint32_t lh_off = rd32(data + cd_off + 42);
    if ((size_t)lh_off + 30 > (size_t)st.st_size ||
        rd32(data + lh_off) != 0x04034b50) {
        fprintf(stderr, "FAIL: local file header not found\n");
        goto done;
    }
    uint32_t name_len = rd16(data + lh_off + 26);
    uint32_t extra_len = rd16(data + lh_off + 28);
    size_t data_off = (size_t)lh_off + 30 + name_len + extra_len;
    if (data_off + comp_size > (size_t)st.st_size) {
        fprintf(stderr, "FAIL: compressed payload is out of bounds\n");
        goto done;
    }

    printf("EOCD at offset %zu\n", eocd);
    printf("Central dir at %u\n", cd_off);
    printf("LFH at %u\n", lh_off);
    printf("Name len: %u, Extra len: %u\n", name_len, extra_len);
    printf("Comp size: %u, Uncomp size: %u\n", comp_size, uncomp_size);
    printf("Method: %u (0=stored, 8=deflated)\n", method);
    printf("Data offset: %zu\n", data_off);
    if (method != 8) {
        fprintf(stderr, "FAIL: fixture entry is not deflated (method %u)\n", method);
        goto done;
    }

    // Save compressed data so the ad-hoc test_debug_inflate tracer can use it.
    FILE *fp = fopen(comp_path, "wb");
    if (!fp || fwrite(data + data_off, 1, comp_size, fp) != comp_size) {
        fprintf(stderr, "FAIL: cannot write %s\n", comp_path);
        if (fp) fclose(fp);
        goto done;
    }
    fclose(fp);
    printf("Wrote %u compressed bytes to %s\n", comp_size, comp_path);

    // Now try our inflater directly.
    size_t out_sz = 0;
    result = zip_inflate(data + data_off, comp_size, &out_sz);
    if (!result) {
        fprintf(stderr, "FAIL: zip_inflate returned NULL\n");
        goto done;
    }
    if (out_sz != uncomp_size) {
        fprintf(stderr, "FAIL: inflate produced %zu bytes, header says %u\n",
                out_sz, uncomp_size);
        goto done;
    }
    printf("Inflate succeeded: %zu bytes\n", out_sz);

    // Now try through the public API and require both paths to agree.
    printf("\n--- Through public API ---\n");
    za = zip_open(zip_path);
    if (!za) { fprintf(stderr, "FAIL: zip_open\n"); goto done; }
    int n = zip_get_num_entries(za);
    printf("Entries: %d\n", n);
    if (n != 1) { fprintf(stderr, "FAIL: expected 1 entry, got %d\n", n); goto done; }
    if (zip_get_entry_size(za, 0) != uncomp_size) {
        fprintf(stderr, "FAIL: entry size %zu, header says %u\n",
                zip_get_entry_size(za, 0), uncomp_size);
        goto done;
    }
    size_t sz = 0;
    void *ext = zip_extract_entry(za, 0, &sz);
    if (!ext) { fprintf(stderr, "FAIL: extract returned NULL\n"); goto done; }
    if (sz != out_sz || memcmp(ext, result, sz) != 0) {
        fprintf(stderr, "FAIL: public extraction differs from zip_inflate\n");
        free(ext);
        goto done;
    }
    printf("Extracted %zu bytes; matches zip_inflate\n", sz);
    free(ext);
    rc = 0;

done:
    if (za) zip_close(za);
    free(result);
    munmap(data, (size_t)st.st_size);
    return rc;
}
