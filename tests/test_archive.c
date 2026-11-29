/* Archive API test: create/list/extract TAR and TAR.GZ, cross-check GZIP
 * members and hostile TAR fixtures.  Built by tests/test_archive.sh with
 * ASan+UBSan; the shell script prepares $W/src and $W/fx first. */
#include "archive.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails;

static void check(int ok, const char *msg) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", msg);
    if (!ok) fails++;
}

static void path_of(char *buf, size_t cap, const char *w, const char *rel) {
    snprintf(buf, cap, "%s/%s", w, rel);
}

static uint8_t *slurp(const char *path, size_t *size) {
    *size = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *p = malloc((size_t)n + 1);
    if (!p) { fclose(f); return NULL; }
    size_t got = fread(p, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) { free(p); return NULL; }
    *size = got;
    return p;
}

static int same_file(const char *a, const char *b) {
    size_t an = 0, bn = 0;
    uint8_t *ad = slurp(a, &an), *bd = slurp(b, &bn);
    int ok = ad && bd && an == bn && memcmp(ad, bd, an) == 0;
    free(ad);
    free(bd);
    return ok;
}

static int exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

static int find_entry(archive_ctx *a, const char *name) {
    for (int i = 0; i < archive_count(a); i++)
        if (archive_entry_name(a, i) && strcmp(archive_entry_name(a, i), name) == 0)
            return i;
    return -1;
}

static int find_long(archive_ctx *a) {
    for (int i = 0; i < archive_count(a); i++) {
        const char *n = archive_entry_name(a, i);
        if (n && strlen(n) > 100) return i;
    }
    return -1;
}

static int extract_to(archive_ctx *a, const char *w, const char *dir,
                      archive_extract_stats *st) {
    char out[4096];
    path_of(out, sizeof(out), w, dir);
    return archive_extract_all_stats(a, out, 0, st);
}

static void test_created(const char *w) {
    char src[4096], tar[4096], tar2[4096], tgz[4096], dec[4096];
    path_of(src, sizeof(src), w, "src");
    path_of(tar, sizeof(tar), w, "created.tar");
    path_of(tar2, sizeof(tar2), w, "created2.tar");
    path_of(tgz, sizeof(tgz), w, "created.tar.gz");
    path_of(dec, sizeof(dec), w, "created-dec.tar");
    check(tar_create(src, tar, 0) == 0, "tar_create");
    check(tar_create(src, tar2, 0) == 0, "tar_create second copy");
    check(same_file(tar, tar2), "tar output is deterministic");
    archive_ctx *a = archive_open(tar);
    check(a != NULL, "open created tar");
    if (!a) return;
    check(archive_count(a) >= 7, "created tar lists files and directories");
    int ai = find_entry(a, "alpha.txt"), bi = find_entry(a, "nested/beta.bin");
    check(ai >= 0 && archive_entry_size(a, ai) == 6, "alpha.txt size");
    check(bi >= 0 && archive_entry_size(a, bi) == 4096, "nested/beta.bin size");
    check(find_entry(a, "empty") >= 0 && archive_entry_size(a, find_entry(a, "empty")) == 0,
          "empty file is stored");
    check(find_long(a) >= 0, "long path uses a long-name record");
    int di = find_entry(a, "nested/");
    check(di >= 0 && archive_entry_is_dir(a, di), "directory entry is marked");
    archive_extract_stats st;
    check(extract_to(a, w, "out1", &st) == 0 && st.files >= 6 && st.unsafe == 0,
          "extract created tar");
    archive_close(a);
    char fa[4096], fb[4096];
    path_of(fa, sizeof(fa), w, "out1/alpha.txt");
    path_of(fb, sizeof(fb), w, "src/alpha.txt");
    check(same_file(fa, fb), "extracted alpha matches source");
    path_of(fa, sizeof(fa), w, "out1/nested/beta.bin");
    path_of(fb, sizeof(fb), w, "src/nested/beta.bin");
    check(same_file(fa, fb), "extracted binary matches source");
    struct stat stt;
    check(stat(fa, &stt) == 0 && (stt.st_mode & 0777) == 0600, "files are 0600");
    path_of(fa, sizeof(fa), w, "out1/nested");
    check(stat(fa, &stt) == 0 && (stt.st_mode & 0777) == 0700, "directories are 0700");

    check(tar_create(src, tgz, 1) == 0, "tar_create gzip");
    a = archive_open(tgz);
    check(a && archive_count(a) == 1 && archive_entry_is_dir(a, 0) == 0,
          "gzip exposes one synthetic entry");
    if (a) {
        const char *name = archive_entry_name(a, 0);
        check(name && strlen(name) > 4 && strcmp(name + strlen(name) - 4, ".out") == 0,
              "gzip entry is named <file>.out");
        archive_close(a);
    }
    check(gzip_decompress_file(tgz, dec, 0) == 0, "decompress tar.gz");
    path_of(fa, sizeof(fa), w, "src/inside.tar");
    check(tar_create(src, fa, 0) != 0 && !exists(fa), "refuse output inside input");
}

static void test_tar_fixtures(const char *w) {
    char p[4096], out[4096];
    path_of(p, sizeof(p), w, "fx/basic.tar");
    archive_ctx *a = archive_open(p);
    check(a && archive_count(a) == 5, "basic tar lists 5 entries");
    if (a) {
        check(find_entry(a, "sub/beta.txt") >= 0, "ustar nested name");
        int li = find_entry(a, "link.txt");
        size_t n = 0;
        void *d = li >= 0 ? archive_extract_entry(a, li, &n) : NULL;
        check(d && n == 9 && memcmp(d, "alpha.txt", 9) == 0, "symlink target text");
        free(d);
        archive_extract_stats st;
        check(extract_to(a, w, "outbasic", &st) == 0 && st.files == 4 && st.dirs == 1,
              "basic tar extraction");
        path_of(out, sizeof(out), w, "outbasic/link.txt");
        struct stat sb;
        check(lstat(out, &sb) == 0 && S_ISLNK(sb.st_mode), "safe symlink created");
        archive_close(a);
    }
    path_of(p, sizeof(p), w, "fx/pax.tar");
    a = archive_open(p);
    check(a && find_long(a) >= 0, "PAX long path listed");
    if (a) {
        int i = find_long(a);
        size_t n = 0;
        void *d = i >= 0 ? archive_extract_entry(a, i, &n) : NULL;
        check(d && n == 4 && memcmp(d, "pax\n", 4) == 0, "PAX long path data");
        free(d);
        archive_close(a);
    }
    path_of(p, sizeof(p), w, "fx/gnu.tar");
    a = archive_open(p);
    check(a && find_long(a) >= 0, "GNU long path listed");
    if (a) {
        int i = find_long(a);
        size_t n = 0;
        void *d = i >= 0 ? archive_extract_entry(a, i, &n) : NULL;
        check(d && n == 4 && memcmp(d, "gnu\n", 4) == 0, "GNU long path data");
        free(d);
        archive_close(a);
    }
    path_of(p, sizeof(p), w, "fx/gpax.tar");
    a = archive_open(p);
    check(a && find_entry(a, "renamed.txt") >= 0, "global PAX path override");
    archive_close(a);
    path_of(p, sizeof(p), w, "fx/empty.tar");
    a = archive_open(p);
    check(a && archive_count(a) == 0, "empty tar opens with 0 entries");
    archive_close(a);
}

static void test_hostile(const char *w) {
    char p[4096], out[4096], f[4096];
    path_of(p, sizeof(p), w, "fx/evil.tar");
    archive_ctx *a = archive_open(p);
    check(a != NULL, "hostile tar still lists");
    if (a) {
        archive_extract_stats st;
        check(extract_to(a, w, "evilout", &st) == 0 && st.files == 1 && st.unsafe >= 6,
              "hostile entries are rejected");
        archive_close(a);
    }
    path_of(f, sizeof(f), w, "escape.txt");
    check(!exists(f), "parent traversal did not escape");
    path_of(f, sizeof(f), w, "evilout/good.txt");
    check(exists(f), "safe hostile-tar member extracted");

    path_of(p, sizeof(p), w, "fx/pivot.tar");
    path_of(out, sizeof(out), w, "pivotout");
    archive_mkdirs(out, 0700);
    char safe[4096];
    path_of(safe, sizeof(safe), w, "pivotout/safe");
    mkdir(safe, 0700);
    a = archive_open(p);
    if (a) {
        archive_extract_stats st;
        check(extract_to(a, w, "pivotout", &st) == 0, "pivot tar extraction");
        archive_close(a);
    }
    path_of(f, sizeof(f), w, "pivotout/safe/file.txt");
    check(!exists(f), "file is not written through a symlinked parent");

    path_of(p, sizeof(p), w, "fx/trunc.tar");
    check(archive_open(p) == NULL, "truncated tar rejected");
    path_of(p, sizeof(p), w, "fx/badsum.tar");
    check(archive_open(p) == NULL, "bad header checksum rejected");
}

static void test_gzip(const char *w) {
    char gz[4096], out[4096], exp[4096], plain[4096], back[4096];
    path_of(gz, sizeof(gz), w, "fx/multi.gz");
    path_of(out, sizeof(out), w, "multi.out");
    path_of(exp, sizeof(exp), w, "fx/multi.expected");
    archive_ctx *a = archive_open(gz);
    check(a && archive_count(a) == 1 && archive_entry_size(a, 0) == 13,
          "multi-member size is the sum");
    archive_close(a);
    check(gzip_decompress_file(gz, out, 0) == 0 && same_file(out, exp),
          "multi-member concatenation and CRCs");
    check(gzip_decompress_file(gz, out, 4) != 0, "output cap is enforced");
    path_of(gz, sizeof(gz), w, "fx/flags.gz");
    path_of(out, sizeof(out), w, "flags.out");
    check(gzip_decompress_file(gz, out, 0) == 0, "FEXTRA/FNAME/FCOMMENT/FHCRC header");
    path_of(exp, sizeof(exp), w, "fx/flags.expected");
    check(same_file(out, exp), "flagged gzip payload");
    path_of(gz, sizeof(gz), w, "fx/badcrc.gz");
    path_of(out, sizeof(out), w, "badcrc.out");
    check(gzip_decompress_file(gz, out, 0) != 0, "CRC mismatch rejected");
    path_of(gz, sizeof(gz), w, "fx/badisize.gz");
    path_of(out, sizeof(out), w, "badisize.out");
    check(gzip_decompress_file(gz, out, 0) != 0, "ISIZE mismatch rejected");
    path_of(gz, sizeof(gz), w, "fx/trunc.gz");
    check(gzip_decompress_file(gz, out, 0) != 0, "truncated gzip rejected");
    path_of(gz, sizeof(gz), w, "fx/reserved.gz");
    check(archive_open(gz) == NULL, "reserved gzip flags rejected");
    path_of(gz, sizeof(gz), w, "fx/empty.gz");
    path_of(out, sizeof(out), w, "empty.out");
    check(gzip_decompress_file(gz, out, 0) == 0 && same_file(out, "/dev/null"),
          "empty gzip decodes to empty output");

    path_of(plain, sizeof(plain), w, "plain.bin");
    path_of(gz, sizeof(gz), w, "plain.bin.gz");
    path_of(back, sizeof(back), w, "plain.bin.out");
    check(gzip_compress_file(plain, gz) == 0, "gzip_compress_file");
    check(gzip_decompress_file(gz, back, 0) == 0 && same_file(plain, back),
          "gzip round-trip matches");
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s WORKDIR\n", argv[0]);
        return 2;
    }
    test_created(argv[1]);
    test_tar_fixtures(argv[1]);
    test_hostile(argv[1]);
    test_gzip(argv[1]);
    printf("%s: %d failure(s)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
