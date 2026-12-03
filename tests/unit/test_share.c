/*
 * Original -share output counts one cluster per small file or directory, including
 * empty directories.
 */
#include "core/share.h"

#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures, checks;

#define CHECK(cond)                                                       \
    do {                                                                  \
        checks++;                                                         \
        if (!(cond)) {                                                    \
            failures++;                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                    \
    do {                                                                  \
        checks++;                                                         \
        long va_ = (long)(a), vb_ = (long)(b);                            \
        if (va_ != vb_) {                                                 \
            failures++;                                                   \
            printf("FAIL %s:%d: got %ld want %ld\n",                      \
                   __FILE__, __LINE__, va_, vb_);                         \
        }                                                                 \
    } while (0)

static char root[256];

static void put_file(const char *rel, const char *contents)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", root, rel);
    FILE *f = fopen(p, "wb");
    if (f) { fputs(contents, f); fclose(f); }
}

static void mkfile(const char *rel)
{
    put_file(rel, "x");
}

static void mkdir_rel(const char *rel)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", root, rel);
    /* 0755 expressed in hexadecimal. */
    mkdir(p, 0x1ED);
}

static void clean(void)
{
    char cmd[512];
    snprintf(cmd, sizeof cmd, "rm -rf %s", root);
    if (system(cmd) != 0) {  }
    snprintf(cmd, sizeof cmd, "mkdir -p %s", root);
    if (system(cmd) != 0) {  }
}

static void test_defaults(void)
{
    share_vol v;
    share_reset(&v);
    /* The default 256 MB free space uses 32768 clusters of 8192 bytes. */
    CHECK_EQ(v.free_clusters, SHARE_CLUSTERS);
    CHECK_EQ(v.cluster_bytes, SHARE_DEFAULT_MB * 1024u * 1024u / SHARE_CLUSTERS);
    CHECK_EQ(v.used_clusters, 0);
    CHECK_EQ(v.img, NULL);
    share_free(&v);
}

static void test_empty(void)
{
    clean();
    share_vol v;
    share_reset(&v);
    /*
     * The original warns "is empty or cannot be read" and still creates a volume
     * with zero used clusters.
     */
    share_scan(&v, root, 256);
    CHECK_EQ(v.is_empty, 1);
    CHECK_EQ(v.used_clusters, 0);
    CHECK_EQ(v.free_clusters + v.used_clusters, 32768);
    CHECK_EQ(share_build(&v), 0);
    CHECK(v.img != NULL);
    share_free(&v);
}

static void test_used_clusters(void)
{
    clean();
    mkfile("x.txt");
    share_vol v;
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 256), 0);
    CHECK_EQ(v.used_clusters, 1);
    CHECK_EQ(v.free_clusters + v.used_clusters, 32769);
    CHECK_EQ(v.is_empty, 0);
    share_free(&v);

    mkdir_rel("sub");
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 256), 0);
    CHECK_EQ(v.used_clusters, 2);
    CHECK_EQ(v.free_clusters + v.used_clusters, 32770);
    share_free(&v);

    mkfile("sub/b.txt");
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 256), 0);
    CHECK_EQ(v.used_clusters, 3);
    CHECK_EQ(v.free_clusters + v.used_clusters, 32771);
    share_free(&v);
}

static void test_small_file_one_cluster(void)
{
    clean();
    mkfile("tiny.txt");
    mkfile("big.txt");
    share_vol v;
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 256), 0);
    CHECK_EQ(v.used_clusters, 2);
    share_free(&v);
}

/* Win32 ATA readback for one root file, one directory and one nested file. */
static void test_build_image(void)
{
    clean();
    mkdir_rel("sub");
    mkfile("Long file name.txt");
    mkfile("sub/b.txt");
    share_vol v;
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 16), 0);
    CHECK_EQ(share_build(&v), 0);
    CHECK_EQ(v.img_size, 33264u * 512);
    if (v.img && v.img_size >= 389u * 512) {
        const uint8_t *boot = v.img + 63 * 512;
        const uint8_t *fat = v.img + 64 * 512;
        const uint8_t *root_dir = v.img + 322 * 512;
        const uint8_t *sub = v.img + 386 * 512;
        CHECK_EQ(v.img[510], 0x55);
        CHECK_EQ(v.img[511], 0xaa);
        CHECK_EQ(v.img[450], 4);
        CHECK_EQ(v.img[454], 63);
        CHECK(memcmp(boot + 3, "MSWIN4.1", 8) == 0);
        CHECK(memcmp(boot + 43, "BEBOXSHARE FAT16   ", 19) == 0);
        CHECK_EQ(boot[13], 1);
        CHECK_EQ(boot[22], 129);
        CHECK(memcmp(fat, v.img + 193 * 512, 129 * 512) == 0);
        CHECK_EQ(fat[0], 0xf8);
        CHECK_EQ(fat[8], 0xff);
        CHECK(memcmp(root_dir, "BEBOXSHARE ", 11) == 0);
        CHECK(memcmp(root_dir + 64, "SUB~1      ", 11) == 0);
        CHECK_EQ(root_dir[96], 0x42);
        CHECK_EQ(root_dir[107], 0x0f);
        CHECK(memcmp(root_dir + 160, "LONGFI~1TXT", 11) == 0);
        CHECK(memcmp(sub + 96, "B~1     TXT", 11) == 0);
        CHECK_EQ(v.img[387 * 512], 'x');
        CHECK_EQ(v.img[388 * 512], 'x');
    }
    share_free(&v);
    CHECK_EQ(v.img, NULL);
}

static void test_sharefree(void)
{
    clean();
    mkfile("x.txt");
    share_vol v;
    share_reset(&v);
    /*
     * The original keeps the free cluster count at 32768 and derives cluster size
     * from -sharefree. At 16 MB that gives 512 bytes per cluster.
     */
    CHECK_EQ(share_scan(&v, root, 16), 0);
    CHECK_EQ(v.free_clusters, SHARE_CLUSTERS);
    CHECK_EQ(v.cluster_bytes, 16u * 1024u * 1024u / SHARE_CLUSTERS);
    CHECK_EQ(v.cluster_bytes, 512);
    CHECK_EQ(v.used_clusters, 1);
    share_free(&v);
}

static void test_loop(void)
{
    clean();
    mkfile("x.txt");
    for (int i = 0; i < 50; i++) {
        share_vol v;
        share_reset(&v);
        if (share_scan(&v, root, 8) == 0) share_build(&v);
        share_free(&v);
    }
    checks++;
}

static int read_first(const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", root, name);
    FILE *file = fopen(path, "rb");
    if (!file) return EOF;
    const int byte = fgetc(file);
    fclose(file);
    return byte;
}

static void test_writeback(void)
{
    clean();
    mkfile("A.TXT");
    mkfile("B.TXT");
    mkfile("C.TXT");
    share_vol v;
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 16), 0);
    CHECK_EQ(share_build(&v), 0);
    if (!v.img) return;
    uint8_t *entries = v.img + 322 * 512;
    CHECK(memcmp(entries + 32, "A       TXT", 11) == 0);
    CHECK(memcmp(entries + 64, "B       TXT", 11) == 0);
    CHECK(memcmp(entries + 96, "C       TXT", 11) == 0);
    v.img[386 * 512] = 'g';
    entries[64] = 0xe5;
    memcpy(entries + 96, "RENAMED TXT", 11);

    char path[512];
    snprintf(path, sizeof path, "%s/A.TXT", root);
    FILE *host = fopen(path, "wb");
    CHECK(host != NULL);
    if (host) { fputs("host", host); fclose(host); }

    /* Invalid directory entries must fail before applying any host changes. */
    entries[96] = '/';
    CHECK_EQ(share_writeback(&v, stdout), -1);
    CHECK_EQ(read_first("B.TXT"), 'x');
    CHECK_EQ(read_first("A.TXT.from-beos"), EOF);
    entries[96] = 'R';
    CHECK_EQ(share_writeback(&v, stdout), 0);
    CHECK_EQ(read_first("A.TXT"), 'h');
    CHECK_EQ(read_first("A.TXT.from-beos"), 'g');
    CHECK_EQ(read_first("B.TXT"), EOF);
    CHECK_EQ(read_first("C.TXT"), EOF);
    CHECK_EQ(read_first("RENAMED.TXT"), 'x');
    share_free(&v);
}

static void test_writeback_retry(void)
{
    clean();
    mkdir_rel("D");
    mkfile("D/OLD.TXT");
    mkfile("A.TXT");
    put_file("Z.TXT", "zz");
    share_vol v;
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 16), 0);
    CHECK_EQ(share_build(&v), 0);
    if (!v.img) { share_free(&v); return; }

    uint8_t *entries = v.img + 322 * 512;
    CHECK(memcmp(entries + 32, "D          ", 11) == 0);
    CHECK(memcmp(entries + 64, "A       TXT", 11) == 0);
    CHECK(memcmp(entries + 96, "Z       TXT", 11) == 0);
    v.img[386 * 512 + 64] = 0xe5; /* Delete D/OLD.TXT. */
    v.img[387 * 512] = 'g';
    memcpy(entries + 96, "RENAMED TXT", 11);
    put_file("A.TXT", "host");

    FILE *log = fopen("/dev/null", "w");
    struct rlimit original;
    void (*old_signal)(int) = signal(SIGXFSZ, SIG_IGN);
    if (log && old_signal != SIG_ERR && getrlimit(RLIMIT_FSIZE, &original) == 0) {
        struct rlimit limited = original;
        limited.rlim_cur = 1;
        if (setrlimit(RLIMIT_FSIZE, &limited) == 0) {
            const int result = share_writeback(&v, log);
            CHECK_EQ(setrlimit(RLIMIT_FSIZE, &original), 0);
            CHECK_EQ(result, -1);
            CHECK_EQ(read_first("A.TXT.from-beos"), 'g');
            CHECK_EQ(read_first("D/OLD.TXT"), 'x');
            CHECK_EQ(read_first("Z.TXT"), 'z');
            CHECK_EQ(read_first("RENAMED.TXT"), EOF);
        } else CHECK(0 && "could not limit file writes");
    } else CHECK(0 && "could not set up file write failure");
    if (old_signal != SIG_ERR) signal(SIGXFSZ, old_signal);
    if (log) fclose(log);

    CHECK_EQ(share_writeback(&v, stdout), 0);
    CHECK_EQ(read_first("D/OLD.TXT"), EOF);
    CHECK_EQ(read_first("Z.TXT"), EOF);
    CHECK_EQ(read_first("RENAMED.TXT"), 'z');
    CHECK_EQ(read_first("A.TXT"), 'h');
    CHECK_EQ(read_first("A.TXT.from-beos"), 'g');
    CHECK_EQ(read_first("A.TXT.from-beos.2"), EOF);
    share_free(&v);
}

static void test_writeback_baseline(void)
{
    clean();
    mkfile("A.TXT");
    share_vol v;
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 16), 0);
    CHECK_EQ(share_build(&v), 0);
    if (!v.img) { share_free(&v); return; }

    v.img[386 * 512] = 'g';
    CHECK_EQ(share_writeback(&v, stdout), 0);
    CHECK_EQ(read_first("A.TXT"), 'g');
    /* Keep using the mounted image when rebuilding the share fails. */
    v.img[386 * 512] = 'x';
    CHECK_EQ(share_writeback(&v, stdout), 0);
    CHECK_EQ(read_first("A.TXT"), 'x');
    CHECK_EQ(read_first("A.TXT.from-beos"), EOF);
    share_free(&v);
}

static int has_spelling(const char *name)
{
    DIR *dir = opendir(root);
    if (!dir) return 0;
    int found = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL)
        if (strcmp(entry->d_name, name) == 0) { found = 1; break; }
    closedir(dir);
    return found;
}

static void test_writeback_case_rename(void)
{
    clean();
    mkdir_rel("DIR");
    mkfile("DIR/A.TXT");
    mkfile("FILE.TXT");
    const int folded = read_first("file.txt") == 'x';
    share_vol v;
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 16), 0);
    CHECK_EQ(share_build(&v), 0);
    if (!v.img) { share_free(&v); return; }

    uint8_t *entries = v.img + 322 * 512;
    CHECK(memcmp(entries + 32, "DIR        ", 11) == 0);
    CHECK(memcmp(entries + 64, "FILE    TXT", 11) == 0);
    entries[32 + 12] = 0x08; /* Lowercase the directory name. */
    entries[64 + 12] = 0x18; /* Lowercase the basename and extension. */
    v.img[387 * 512] = 'g';
    CHECK_EQ(share_writeback(&v, stdout), 0);
    CHECK(has_spelling("dir"));
    CHECK(has_spelling("file.txt"));
    CHECK(!has_spelling("DIR"));
    CHECK(!has_spelling("FILE.TXT"));
    CHECK_EQ(read_first("dir/A.TXT"), 'x');
    CHECK_EQ(read_first("file.txt"), 'g');
    CHECK_EQ(read_first("file.txt.from-beos"), EOF);
    if (folded) CHECK(!has_spelling("dir.from-beos"));
    share_free(&v);
}

#ifdef UF_IMMUTABLE
static void test_writeback_case_rename_retry(void)
{
    clean();
    mkfile("FILE.TXT");
    mkfile("OLD.TXT");
    if (read_first("file.txt") == EOF) return;
    share_vol v;
    share_reset(&v);
    CHECK_EQ(share_scan(&v, root, 16), 0);
    CHECK_EQ(share_build(&v), 0);
    if (!v.img) { share_free(&v); return; }

    uint8_t *entries = v.img + 322 * 512;
    entries[32 + 12] = 0x18;
    entries[64] = 0xe5;
    char locked[512];
    snprintf(locked, sizeof locked, "%s/FILE.TXT", root);
    const int lock_result = chflags(locked, UF_IMMUTABLE);
    CHECK_EQ(lock_result, 0);
    if (lock_result == 0) {
        const int result = share_writeback(&v, stdout);
        CHECK_EQ(chflags(locked, 0), 0);
        CHECK_EQ(result, -1);
        CHECK(has_spelling("FILE.TXT"));
        CHECK(!has_spelling("file.txt"));
        CHECK_EQ(read_first("OLD.TXT"), 'x');
        CHECK_EQ(share_writeback(&v, stdout), 0);
        CHECK(has_spelling("file.txt"));
        CHECK_EQ(read_first("file.txt"), 'x');
        CHECK_EQ(read_first("OLD.TXT"), EOF);
    }
    share_free(&v);
}
#endif

int main(void)
{
    snprintf(root, sizeof root, "/tmp/bebox-test-share.XXXXXX");
    if (!mkdtemp(root)) return 1;

    test_defaults();
    test_empty();
    test_used_clusters();
    test_small_file_one_cluster();
    test_build_image();
    test_sharefree();
    test_writeback();
    test_writeback_retry();
    test_writeback_baseline();
    test_writeback_case_rename();
#ifdef UF_IMMUTABLE
    test_writeback_case_rename_retry();
#endif
    test_loop();

    clean();
    rmdir(root);
    printf("test_share: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
