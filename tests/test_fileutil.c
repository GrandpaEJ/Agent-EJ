/*
 * test_fileutil.c — functional tests for the native file utilities.
 *
 * Covers MD5/RFC vectors, streaming hashes against coreutils when present,
 * batch rename collisions and rollback behaviour, chmod/chown, duplicate
 * grouping (including hard links), disk usage, split/join round-trips,
 * hostile file names and the cJSON tool wrappers.
 */
#include "fileutil.h"
#include "cJSON.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static int fails;
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

/* tool_fileutil.c calls this dispatcher helper. */
int is_path_safe(const char *path) { return path && *path; }

static int write_mem(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = (len == 0 || fwrite(data, 1, len, f) == len);
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

static int write_str(const char *path, const char *s) {
    return write_mem(path, s, strlen(s));
}

static long read_mem(const char *path, void *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, cap, f);
    int extra = fgetc(f) != EOF;
    fclose(f);
    return extra ? -1 : (long)n;
}

static int exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

static void concat3(char *out, size_t cap, const char *a, const char *b, const char *c) {
    size_t al = strlen(a), bl = strlen(b), cl = strlen(c);
    if (al + bl + cl >= cap) { if (cap) out[0] = '\0'; return; }
    memcpy(out, a, al); memcpy(out + al, b, bl); memcpy(out + al + bl, c, cl + 1);
}

static void join(char *out, size_t cap, const char *a, const char *b) {
    concat3(out, cap, a, "/", b);
}

static void part_at(char *out, size_t cap, const char *prefix, unsigned idx) {
    char suffix[24];
    snprintf(suffix, sizeof(suffix), ".part%03u", idx);
    concat3(out, cap, prefix, suffix, "");
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                char child[2048];
                join(child, sizeof(child), path, e->d_name);
                rm_rf(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

static cJSON *jparse(const char *s) {
    cJSON *j = cJSON_Parse(s);
    CHECK(j != NULL);
    return j;
}

static cJSON *jget(cJSON *o, const char *k) {
    cJSON *v = cJSON_GetObjectItem(o, k);
    CHECK(v != NULL);
    return v;
}

static double jnum(cJSON *o, const char *k) {
    cJSON *v = jget(o, k);
    CHECK(v && cJSON_IsNumber(v));
    return v ? v->valuedouble : -1;
}

static const char *jstr(cJSON *o, const char *k) {
    cJSON *v = jget(o, k);
    CHECK(v && cJSON_IsString(v));
    return v && v->valuestring ? v->valuestring : "";
}

static void check_status(const char *json, int status) {
    cJSON *j = jparse(json);
    if (j) {
        CHECK(jnum(j, "status") == (double)status);
        cJSON_Delete(j);
    }
}

static const char *hash_token(const char *text, const char *name, char *out, size_t cap) {
    const char *p = strstr(text, name);
    if (!p) return NULL;
    p += strlen(name);
    if (*p++ != '=') return NULL;
    size_t i = 0;
    while (p[i] && p[i] != ' ' && i + 1 < cap) { out[i] = p[i]; i++; }
    out[i] = '\0';
    return out;
}

static void check_coreutils_hash(const char *tool, const char *path, const char *hex) {
    char cmd[1200], line[256];
    snprintf(cmd, sizeof(cmd), "%s '%s' 2>/dev/null", tool, path);
    FILE *p = popen(cmd, "r");
    if (!p) return;
    if (fgets(line, sizeof(line), p) && strlen(hex) <= strlen(line)) {
        if (strncmp(line, hex, strlen(hex)) != 0)
            fprintf(stderr, "FAIL %s mismatch for %s\n", tool, path);
        CHECK(strncmp(line, hex, strlen(hex)) == 0);
    }
    pclose(p);
}

static void make_tree(const char *base) {
    char p[1024];
    mkdir(base, 0755);
    join(p, sizeof(p), base, "a"); mkdir(p, 0755);
    join(p, sizeof(p), base, "b"); mkdir(p, 0755);
    join(p, sizeof(p), base, "c"); mkdir(p, 0755);
    join(p, sizeof(p), base, "d"); mkdir(p, 0755);
}

static void test_md5(void) {
    static const struct { const char *in, *hex; } vec[] = {
        { "", "d41d8cd98f00b204e9800998ecf8427e" },
        { "abc", "900150983cd24fb0d6963f7d28e17f72" },
        { "message digest", "f96b697d7cb7938d525a2f31aaf161d0" },
        { "abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b" },
        { "12345678901234567890123456789012345678901234567890123456789012345678901234567890",
          "57edf4a22be3c955ac49da2e2107b67a" }
    };
    for (size_t i = 0; i < sizeof(vec) / sizeof(vec[0]); i++) {
        uint8_t d[16]; char hex[33];
        md5(vec[i].in, strlen(vec[i].in), d);
        md5_hex(d, hex);
        CHECK(strcmp(hex, vec[i].hex) == 0);
    }
    md5_ctx c; uint8_t d[16]; char hex[33]; char chunk[1000];
    memset(chunk, 'a', sizeof(chunk));
    md5_init(&c);
    for (int i = 0; i < 1000; i++) md5_update(&c, chunk, sizeof(chunk));
    md5_final(&c, d); md5_hex(d, hex);
    CHECK(strcmp(hex, "7707d6ae4e027c70eea2a935c2296f21") == 0);
}

static void test_hash(const char *base) {
    char p[1024], text[FU_HASH_TEXT_MAX], tok[96];
    join(p, sizeof(p), base, "abc.txt");
    CHECK(write_str(p, "abc") == 0);
    CHECK(hash_file(p, FU_HASH_ALL, text, sizeof(text)) == 0);
    const char *t;
    t = hash_token(text, "md5", tok, sizeof(tok)); CHECK(t && !strcmp(t, "900150983cd24fb0d6963f7d28e17f72"));
    t = hash_token(text, "sha1", tok, sizeof(tok)); CHECK(t && !strcmp(t, "a9993e364706816aba3e25717850c26c9cd0d89d"));
    t = hash_token(text, "sha256", tok, sizeof(tok)); CHECK(t && !strcmp(t,
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    t = hash_token(text, "crc32", tok, sizeof(tok)); CHECK(t && !strcmp(t, "352441c2"));

    join(p, sizeof(p), base, "big.bin");
    size_t n = 200000;
    unsigned char *buf = malloc(n);
    CHECK(buf != NULL);
    if (!buf) return;
    for (size_t i = 0; i < n; i++) buf[i] = (unsigned char)(i * 131u + 7u);
    CHECK(write_mem(p, buf, n) == 0);
    free(buf);
    CHECK(hash_file(p, FU_HASH_MD5 | FU_HASH_SHA256, text, sizeof(text)) == 0);
    const char *md5v = hash_token(text, "md5", tok, sizeof(tok));
    char md5copy[65]; snprintf(md5copy, sizeof(md5copy), "%s", md5v ? md5v : "");
    check_coreutils_hash("md5sum", p, md5copy);
    const char *shav = hash_token(text, "sha256", tok, sizeof(tok));
    char shacopy[65]; snprintf(shacopy, sizeof(shacopy), "%s", shav ? shav : "");
    check_coreutils_hash("sha256sum", p, shacopy);

    CHECK(hash_file(p, 0, text, sizeof(text)) != 0);
    CHECK(hash_file(p, FU_HASH_MD5, text, 8) != 0);
}

static void test_rename(const char *base) {
    char dir[1024], p[1024], q[1024];
    join(dir, sizeof(dir), base, "rename");
    mkdir(dir, 0755);
    join(p, sizeof(p), dir, "a.txt"); CHECK(write_str(p, "a") == 0);
    join(p, sizeof(p), dir, "b.txt"); CHECK(write_str(p, "b") == 0);
    join(p, sizeof(p), dir, "c.log"); CHECK(write_str(p, "c") == 0);
    join(p, sizeof(p), dir, "sub"); mkdir(p, 0755);
    join(q, sizeof(q), p, "d.txt"); CHECK(write_str(q, "d") == 0);
    join(p, sizeof(p), dir, "link.txt");
    int have_link = symlink("a.txt", p) == 0;

    fu_rename_stats st;
    char *rep = NULL;
    int rc = batch_rename(dir, ".txt", ".md", "", "", 1, 0, 0, &st, &rep);
    CHECK(rc == 0 && rep != NULL);
    if (rep) {
        check_status(rep, 0);
        cJSON *j = jparse(rep);
        if (j) {
            CHECK(jnum(j, "renamed") == 2);
            CHECK(jnum(j, "failed") == 0);
            CHECK(jnum(j, "skipped") >= (have_link ? 3 : 2));
            cJSON_Delete(j);
        }
    }
    free(rep);
    join(p, sizeof(p), dir, "a.md"); CHECK(exists(p));
    join(p, sizeof(p), dir, "b.md"); CHECK(exists(p));
    join(p, sizeof(p), dir, "c.log"); CHECK(exists(p));
    join(p, sizeof(p), dir, "sub/d.txt"); CHECK(exists(p));
    join(p, sizeof(p), dir, "link.txt"); CHECK(!have_link || exists(p));

    rep = NULL;
    rc = batch_rename(dir, ".md", ".x", "", "", 1, 1, 0, &st, &rep);
    CHECK(rc == 0 && rep != NULL);
    CHECK(st.renamed == 2);
    join(p, sizeof(p), dir, "a.md"); CHECK(exists(p));
    join(p, sizeof(p), dir, "a.x"); CHECK(!exists(p));
    if (rep) { cJSON *j = jparse(rep); if (j) { CHECK(cJSON_IsTrue(jget(j, "dry_run"))); cJSON_Delete(j); } }
    free(rep);

    rep = NULL;
    rc = batch_rename(dir, ".txt", ".sql", "", "", 1, 0, 1, &st, &rep);
    CHECK(rc == 0);
    join(p, sizeof(p), dir, "sub/d.sql"); CHECK(exists(p));
    free(rep);

    /* numbering: sorted x then y */
    char ndir[1024], np[1024];
    join(ndir, sizeof(ndir), base, "numbers"); mkdir(ndir, 0755);
    join(np, sizeof(np), ndir, "x.dat"); CHECK(write_str(np, "x") == 0);
    join(np, sizeof(np), ndir, "y.dat"); CHECK(write_str(np, "y") == 0);
    rep = NULL;
    rc = batch_rename(ndir, ".dat", "", "file_%03d_", ".dat", 7, 0, 0, &st, &rep);
    CHECK(rc == 0);
    join(np, sizeof(np), ndir, "file_007_x.dat"); CHECK(exists(np));
    join(np, sizeof(np), ndir, "file_008_y.dat"); CHECK(exists(np));
    free(rep);

    /* prefix/suffix wrap the stem, never the extension */
    char sdir[1024], sp[1024];
    join(sdir, sizeof(sdir), base, "suffix"); mkdir(sdir, 0755);
    join(sp, sizeof(sp), sdir, "a.txt"); CHECK(write_str(sp, "a") == 0);
    join(sp, sizeof(sp), sdir, "b.tar.gz"); CHECK(write_str(sp, "b") == 0);
    join(sp, sizeof(sp), sdir, ".hidden"); CHECK(write_str(sp, "h") == 0);
    rep = NULL;
    rc = batch_rename(sdir, "", "", "pre_", "_x", 1, 0, 0, &st, &rep);
    CHECK(rc == 0 && st.renamed == 3);
    join(sp, sizeof(sp), sdir, "pre_a_x.txt"); CHECK(exists(sp));
    join(sp, sizeof(sp), sdir, "pre_b.tar_x.gz"); CHECK(exists(sp));
    join(sp, sizeof(sp), sdir, "pre_.hidden_x"); CHECK(exists(sp));
    join(sp, sizeof(sp), sdir, "pre_a.txt_x"); CHECK(!exists(sp));
    free(rep);

    /* the %d counter stays in the stem when the extension changes */
    char tdir[1024], tp[1024];
    join(tdir, sizeof(tdir), base, "stemnum"); mkdir(tdir, 0755);
    join(tp, sizeof(tp), tdir, "a.txt"); CHECK(write_str(tp, "a") == 0);
    rep = NULL;
    rc = batch_rename(tdir, ".txt", ".md", "n%03d_", "_z", 1, 0, 0, &st, &rep);
    CHECK(rc == 0 && st.renamed == 1);
    join(tp, sizeof(tp), tdir, "n001_a_z.md"); CHECK(exists(tp));
    free(rep);

    /* collision: whole batch is skipped and nothing is clobbered */
    char cdir[1024], cp[1024];
    join(cdir, sizeof(cdir), base, "collide"); mkdir(cdir, 0755);
    join(cp, sizeof(cp), cdir, "one"); CHECK(write_str(cp, "one") == 0);
    join(cp, sizeof(cp), cdir, "two"); CHECK(write_str(cp, "two") == 0);
    rep = NULL;
    rc = batch_rename(cdir, "one", "two", "", "", 1, 0, 0, &st, &rep);
    CHECK(rc == 0 && st.failed >= 1 && st.renamed == 0);
    join(cp, sizeof(cp), cdir, "one"); CHECK(exists(cp));
    join(cp, sizeof(cp), cdir, "two");
    char content[32] = {0};
    CHECK(read_mem(cp, content, sizeof(content)) == 3 && strcmp(content, "two") == 0);
    free(rep);

    /* hostile name + traversal rejection */
    char hdir[1024], hp[1024], hnew[1024];
    join(hdir, sizeof(hdir), base, "hostile"); mkdir(hdir, 0755);
    const char *evil = "we\"ird\\name\n.txt";
    join(hp, sizeof(hp), hdir, evil);
    CHECK(write_str(hp, "evil") == 0);
    rep = NULL;
    rc = batch_rename(hdir, ".txt", ".md", "", "", 1, 0, 0, &st, &rep);
    CHECK(rc == 0 && st.renamed == 1);
    join(hnew, sizeof(hnew), hdir, "we\"ird\\name\n.md");
    CHECK(exists(hnew));
    if (rep) { cJSON *j = jparse(rep); cJSON_Delete(j); }
    free(rep);
    rep = NULL;
    rc = batch_rename(hdir, ".md", "/tmp/escape", "", "", 1, 0, 0, &st, &rep);
    CHECK(rc == 0 && st.failed == 1 && st.renamed == 0);
    CHECK(exists(hnew));
    free(rep);
}

static void test_perms(const char *base) {
    char dir[1024], p[1024], q[1024];
    join(dir, sizeof(dir), base, "perms"); mkdir(dir, 0755);
    join(p, sizeof(p), dir, "file"); CHECK(write_str(p, "x") == 0);
    fu_perm_stats st;
    CHECK(chmod_path(p, 0751, 0, &st) == 0);
    CHECK(st.changed == 1 && st.failed == 0);
    struct stat sb;
    CHECK(lstat(p, &sb) == 0 && (sb.st_mode & 07777) == 0751);

    join(q, sizeof(q), dir, "sub"); mkdir(q, 0755);
    join(p, sizeof(p), q, "deep"); CHECK(write_str(p, "d") == 0);
    CHECK(chmod_path(q, 0700, 1, &st) == 0);
    CHECK(st.changed == 2 && st.failed == 0);
    CHECK(lstat(q, &sb) == 0 && (sb.st_mode & 07777) == 0700);
    join(p, sizeof(p), q, "deep");
    CHECK(lstat(p, &sb) == 0 && (sb.st_mode & 07777) == 0700);

    join(p, sizeof(p), dir, "target"); CHECK(write_str(p, "t") == 0);
    CHECK(chmod_path(p, 0640, 0, &st) == 0);
    join(q, sizeof(q), dir, "slink");
    if (symlink("target", q) == 0) {
        CHECK(chmod_path(q, 0600, 0, &st) == 0);
        CHECK(st.skipped == 1 && st.changed == 0);
        CHECK(lstat(p, &sb) == 0 && (sb.st_mode & 07777) == 0640);
    }

    join(p, sizeof(p), dir, "own"); CHECK(write_str(p, "o") == 0);
    CHECK(chown_path(p, (long)getuid(), (long)getgid(), 0, &st) == 0);
    CHECK(st.changed == 1 && st.failed == 0);
    CHECK(lstat(p, &sb) == 0 && sb.st_uid == getuid() && sb.st_gid == getgid());
}

static void chmod_case(const char *path, int is_string, double num,
                       const char *text, int want_status, unsigned want_bits,
                       const char *want_mode) {
    cJSON *a = cJSON_CreateObject();
    CHECK(a != NULL);
    if (!a) return;
    cJSON_AddStringToObject(a, "path", path);
    if (is_string) cJSON_AddStringToObject(a, "mode", text);
    else cJSON_AddNumberToObject(a, "mode", num);
    char *r = execute_chmod_path(a);
    cJSON_Delete(a);
    CHECK(r != NULL);
    if (!r) return;
    cJSON *j = jparse(r);
    if (j) {
        CHECK(jnum(j, "status") == (double)want_status);
        if (want_status == 0) {
            CHECK(strcmp(jstr(j, "mode"), want_mode) == 0);
            struct stat sb;
            CHECK(lstat(path, &sb) == 0);
            CHECK((sb.st_mode & 07777) == want_bits);
        } else {
            CHECK(strstr(jstr(j, "error"), "mode") != NULL);
        }
        cJSON_Delete(j);
    }
    free(r);
}

static void test_modes(const char *base) {
    char p[1024];
    join(p, sizeof(p), base, "modefile");
    CHECK(write_str(p, "m") == 0);

    /* numeric octal digits: 755 -> 0755 */
    chmod_case(p, 0, 755, NULL, 0, 0755, "0755");
    /* string, with and without the optional leading zero */
    chmod_case(p, 1, 0, "0755", 0, 0755, "0755");
    chmod_case(p, 1, 0, "755", 0, 0755, "0755");
    /* CLI base-0 parse of mode=0755 becomes number 493 */
    chmod_case(p, 0, 493, NULL, 0, 0755, "0755");
    /* zero and full 12-bit mode */
    chmod_case(p, 0, 0, NULL, 0, 0, "0000");
    chmod_case(p, 1, 0, "07777", 0, 07777, "7777");
    chmod_case(p, 0, 4095, NULL, 0, 07777, "7777");
    /* invalid octal digits are rejected with an explanatory error */
    chmod_case(p, 1, 0, "999", 1, 0, NULL);
    chmod_case(p, 0, 999, NULL, 1, 0, NULL);
    chmod_case(p, 1, 0, "8", 1, 0, NULL);
    chmod_case(p, 0, 4096, NULL, 1, 0, NULL);

    cJSON *a = cJSON_CreateObject();
    CHECK(a != NULL);
    if (a) {
        cJSON_AddStringToObject(a, "path", p);
        char *r = execute_chmod_path(a);
        CHECK(r != NULL);
        if (r) { check_status(r, 1); free(r); }
        cJSON_Delete(a);
    }
    CHECK(chmod(p, 0644) == 0);
}

static void test_duplicates(const char *base) {
    char root[1024], p[1024], q[1024];
    join(root, sizeof(root), base, "dups");
    make_tree(root);
    char data[4096];
    memset(data, 'Q', sizeof(data));
    join(p, sizeof(p), root, "a/f1"); CHECK(write_mem(p, data, sizeof(data)) == 0);
    join(q, sizeof(q), root, "a/f2"); CHECK(write_mem(q, data, sizeof(data)) == 0);
    join(p, sizeof(p), root, "b/f3"); CHECK(write_mem(p, data, sizeof(data)) == 0);
    join(p, sizeof(p), root, "c/other"); CHECK(write_str(p, "different") == 0);
    join(p, sizeof(p), root, "d/unique"); CHECK(write_str(p, "unique") == 0);
    join(p, sizeof(p), root, "a/f1");
    join(q, sizeof(q), root, "a/hard");
    int have_hard = link(p, q) == 0;
    join(q, sizeof(q), root, "a/slink");
    int have_link = symlink("f1", q) == 0;

    char *json = NULL;
    CHECK(find_duplicates(root, 1, 1000, &json) == 0 && json != NULL);
    if (json) {
        cJSON *j = jparse(json);
        if (j) {
            CHECK(jnum(j, "status") == 0);
            CHECK(jnum(j, "groups") == 1);
            CHECK(jnum(j, "duplicate_files") == 3);
            CHECK(jnum(j, "wasted_bytes") == 2.0 * (double)sizeof(data));
            if (have_hard) CHECK(jnum(j, "hardlinks_skipped") >= 1);
            cJSON *groups = jget(j, "duplicates");
            if (groups) {
                CHECK(cJSON_GetArraySize(groups) == 1);
                cJSON *g = cJSON_GetArrayItem(groups, 0);
                CHECK(g && jnum(g, "count") == 3);
            }
            cJSON_Delete(j);
        }
    }
    free(json);

    /* zero-length files are skipped by the default min_size */
    join(p, sizeof(p), root, "c/empty"); CHECK(write_mem(p, "", 0) == 0);
    json = NULL;
    CHECK(find_duplicates(root, 1, 1000, &json) == 0);
    if (json) { cJSON *j = jparse(json); if (j) { CHECK(jnum(j, "groups") == 1); cJSON_Delete(j); } }
    free(json);
    (void)have_link;
}

static void test_disk_usage(const char *base) {
    char root[1024], p[1024];
    join(root, sizeof(root), base, "usage"); mkdir(root, 0755);
    join(p, sizeof(p), root, "sub"); mkdir(p, 0755);
    join(p, sizeof(p), root, "sub/deep"); mkdir(p, 0755);
    join(p, sizeof(p), root, "a"); CHECK(write_str(p, "0123456789") == 0);
    join(p, sizeof(p), root, "sub/b"); CHECK(write_mem(p, "01234567890123456789", 20) == 0);
    join(p, sizeof(p), root, "sub/deep/c"); CHECK(write_mem(p, "012345678901234567890123456789", 30) == 0);
    join(p, sizeof(p), root, "link");
    int have_link = symlink("/etc/passwd", p) == 0;

    (void)have_link;
    char *json = NULL;
    CHECK(disk_usage(root, 2, 10, &json) == 0 && json != NULL);
    if (json) {
        cJSON *j = jparse(json);
        if (j) {
            CHECK(jnum(j, "total_bytes") == 60);
            CHECK(jnum(j, "total_files") == 3);
            CHECK(jnum(j, "dirs") == 3);
            cJSON *top = jget(j, "top");
            if (top) {
                CHECK(cJSON_GetArraySize(top) == 3);
                cJSON *first = cJSON_GetArrayItem(top, 0);
                CHECK(first && strcmp(jstr(first, "path"), root) == 0);
                CHECK(first && jnum(first, "bytes") == 60);
                cJSON *second = cJSON_GetArrayItem(top, 1);
                CHECK(second && jnum(second, "bytes") == 50);
            }
            cJSON_Delete(j);
        }
    }
    free(json);

    json = NULL;
    CHECK(disk_usage(root, 0, 1, &json) == 0);
    if (json) {
        cJSON *j = jparse(json);
        if (j) {
            CHECK(jnum(j, "total_bytes") == 60);
            CHECK(jnum(j, "dirs") == 1);
            cJSON_Delete(j);
        }
    }
    free(json);
}

static void test_split_join(const char *base) {
    char p[1024], prefix[1024], out[1024], part[1024];
    uint8_t data[95];
    for (size_t i = 0; i < sizeof(data); i++) data[i] = (uint8_t)(i * 3 + 1);
    join(p, sizeof(p), base, "payload.bin");
    CHECK(write_mem(p, data, sizeof(data)) == 0);
    join(prefix, sizeof(prefix), base, "payload.part");
    unsigned parts = 0; uint64_t bytes = 0; char err[256];
    CHECK(split_file(p, prefix, 32, &parts, &bytes, err, sizeof(err)) == 0);
    CHECK(parts == 3 && bytes == sizeof(data));
    for (unsigned i = 1; i <= 3; i++) {
        part_at(part, sizeof(part), prefix, i);
        CHECK(exists(part));
    }
    join(out, sizeof(out), base, "joined.bin");
    unlink(out);
    CHECK(join_file(prefix, out, parts, &bytes, err, sizeof(err)) == 0);
    uint8_t back[128];
    long n = read_mem(out, back, sizeof(back));
    CHECK(n == (long)sizeof(data) && memcmp(back, data, sizeof(data)) == 0);
    CHECK(bytes == sizeof(data));

    join(p, sizeof(p), base, "empty.bin");
    CHECK(write_mem(p, "", 0) == 0);
    join(prefix, sizeof(prefix), base, "empty.part");
    parts = 0; bytes = 0;
    CHECK(split_file(p, prefix, 10, &parts, &bytes, err, sizeof(err)) == 0);
    CHECK(parts == 1 && bytes == 0);
    join(out, sizeof(out), base, "empty.joined");
    unlink(out);
    CHECK(join_file(prefix, out, parts, &bytes, err, sizeof(err)) == 0);
    CHECK(bytes == 0 && exists(out));

    join(out, sizeof(out), base, "keep.bin");
    CHECK(write_str(out, "keep") == 0);
    CHECK(join_file(prefix, out, parts, &bytes, err, sizeof(err)) != 0);
    char keep[16] = {0};
    CHECK(read_mem(out, keep, sizeof(keep)) == 4 && strcmp(keep, "keep") == 0);

    /* split failure must not overwrite an existing part */
    join(p, sizeof(p), base, "clash.bin");
    CHECK(write_str(p, "0123456789") == 0);
    join(prefix, sizeof(prefix), base, "clash.part");
    part_at(part, sizeof(part), prefix, 1);
    CHECK(write_str(part, "old") == 0);
    CHECK(split_file(p, prefix, 5, &parts, &bytes, err, sizeof(err)) != 0);
    char old[8] = {0};
    CHECK(read_mem(part, old, sizeof(old)) == 3 && strcmp(old, "old") == 0);
}

static cJSON *args_new(void) { return cJSON_CreateObject(); }

static void test_tools(const char *base) {
    char p[1024], dir[1024], prefix[1024], out[1024];
    join(p, sizeof(p), base, "abc.txt");
    cJSON *a = args_new();
    cJSON_AddStringToObject(a, "path", p);
    cJSON_AddStringToObject(a, "algorithms", "md5,sha256");
    char *r = execute_hash_file(a);
    CHECK(r != NULL);
    if (r) {
        cJSON *j = jparse(r);
        if (j) {
            CHECK(jnum(j, "status") == 0);
            CHECK(strcmp(jstr(j, "md5"), "900150983cd24fb0d6963f7d28e17f72") == 0);
            cJSON_Delete(j);
        }
    }
    free(r);
    cJSON_Delete(a);

    join(p, sizeof(p), base, "tool.chmod");
    CHECK(write_str(p, "x") == 0);
    a = args_new();
    cJSON_AddStringToObject(a, "path", p);
    cJSON_AddStringToObject(a, "mode", "0640");
    r = execute_chmod_path(a);
    CHECK(r != NULL);
    if (r) {
        cJSON *j = jparse(r);
        if (j) { CHECK(jnum(j, "status") == 0); CHECK(jnum(j, "changed") == 1); cJSON_Delete(j); }
    }
    free(r); cJSON_Delete(a);
    struct stat sb;
    CHECK(lstat(p, &sb) == 0 && (sb.st_mode & 07777) == 0640);

    a = args_new();
    cJSON_AddStringToObject(a, "path", p);
    cJSON_AddNumberToObject(a, "uid", (double)getuid());
    cJSON_AddNumberToObject(a, "gid", (double)getgid());
    r = execute_chown_path(a);
    CHECK(r != NULL);
    if (r) { check_status(r, 0); free(r); }
    cJSON_Delete(a);

    join(dir, sizeof(dir), base, "toolrename"); mkdir(dir, 0755);
    join(p, sizeof(p), dir, "t.txt"); CHECK(write_str(p, "t") == 0);
    a = args_new();
    cJSON_AddStringToObject(a, "dir", dir);
    cJSON_AddStringToObject(a, "pattern", ".txt");
    cJSON_AddStringToObject(a, "replacement", ".md");
    r = execute_batch_rename(a);
    CHECK(r != NULL);
    if (r) {
        cJSON *j = jparse(r);
        if (j) { CHECK(jnum(j, "status") == 0); CHECK(jnum(j, "renamed") == 1); cJSON_Delete(j); }
    }
    free(r); cJSON_Delete(a);
    join(p, sizeof(p), dir, "t.md"); CHECK(exists(p));

    join(p, sizeof(p), base, "payload.bin");
    join(prefix, sizeof(prefix), base, "tool.part");
    a = args_new();
    cJSON_AddStringToObject(a, "path", p);
    cJSON_AddStringToObject(a, "out_prefix", prefix);
    cJSON_AddNumberToObject(a, "chunk_size", 40);
    r = execute_split_file(a);
    CHECK(r != NULL);
    unsigned parts = 0;
    if (r) {
        cJSON *j = jparse(r);
        if (j) {
            CHECK(jnum(j, "status") == 0);
            parts = (unsigned)jnum(j, "parts");
            CHECK(parts == 3);
            cJSON_Delete(j);
        }
    }
    free(r); cJSON_Delete(a);
    join(out, sizeof(out), base, "tool.joined");
    unlink(out);
    a = args_new();
    cJSON_AddStringToObject(a, "prefix", prefix);
    cJSON_AddStringToObject(a, "out", out);
    cJSON_AddNumberToObject(a, "parts", (double)parts);
    r = execute_join_file(a);
    CHECK(r != NULL);
    if (r) { check_status(r, 0); free(r); }
    cJSON_Delete(a);
    CHECK(exists(out));

    a = args_new();
    cJSON_AddStringToObject(a, "root", base);
    r = execute_disk_usage(a);
    CHECK(r != NULL);
    if (r) { check_status(r, 0); free(r); }
    cJSON_Delete(a);

    a = args_new();
    cJSON_AddStringToObject(a, "root", base);
    r = execute_find_duplicates(a);
    CHECK(r != NULL);
    if (r) { check_status(r, 0); free(r); }
    cJSON_Delete(a);

    a = args_new();
    r = execute_hash_file(a);
    CHECK(r != NULL);
    if (r) { check_status(r, 1); free(r); }
    cJSON_Delete(a);
}

int main(void) {
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    char base[512];
    snprintf(base, sizeof(base), "%s/ejfu-XXXXXX", tmp);
    if (!mkdtemp(base)) {
        perror("mkdtemp");
        return 1;
    }

    test_md5();
    test_hash(base);
    test_rename(base);
    test_perms(base);
    test_modes(base);
    test_duplicates(base);
    test_disk_usage(base);
    test_split_join(base);
    test_tools(base);

    rm_rf(base);
    if (fails) {
        fprintf(stderr, "FAIL: %d fileutil check(s)\n", fails);
        return 1;
    }
    printf("ok: fileutil tests passed\n");
    return 0;
}
