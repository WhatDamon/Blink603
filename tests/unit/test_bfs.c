#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "disk/bfs.h"
#include "disk/disk.h"

static int g_fail;
static int g_checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            g_fail++;                                                       \
        }                                                                    \
    } while (0)

#define CHECK_STR(got, want)                                                 \
    do {                                                                     \
        g_checks++;                                                          \
        if (strcmp((got), (want)) != 0) {                                    \
            printf("FAIL %s:%d: got \"%s\" want \"%s\"\n", __FILE__,        \
                   __LINE__, (got), (want));                                 \
            g_fail++;                                                       \
        }                                                                    \
    } while (0)

#define CHECK_INT(got, want)                                                 \
    do {                                                                     \
        g_checks++;                                                          \
        long long g_ = (long long)(got), w_ = (long long)(want);             \
        if (g_ != w_) {                                                      \
            printf("FAIL %s:%d: got %lld want %lld\n", __FILE__, __LINE__,   \
                   g_, w_);                                                  \
            g_fail++;                                                       \
        }                                                                    \
    } while (0)

static void test_invalid_volume(void)
{
    static const uint8_t blank[4096] = {0};
    bebox_disk disk;
    bfs_volume volume;
    CHECK_INT(bebox_disk_open_memory(&disk, "blank.img", blank, sizeof blank), 0);
    CHECK_INT(bfs_open(&volume, &disk, 0), BFS_ERR_NO_VOLUME);
    bebox_disk_close(&disk);
}

static void put_be(uint8_t *dest, uint64_t value, unsigned bytes)
{
    while (bytes) {
        dest[--bytes] = (uint8_t)value;
        value >>= 8;
    }
}

static void test_format_block_sizes(void)
{
    static const char contents[] = "test kernel data";
    for (unsigned shift = 10; shift <= 12; ++shift) {
        const unsigned size = 1u << shift;
        uint8_t image[8 * 4096] = {0};
        memcpy(image, "Setup", sizeof "Setup");
        put_be(image + 0x20, BFS_SUPER_MAGIC_BE, 4);
        put_be(image + 0x24, BFS_BYTE_ORDER_BE, 4);
        put_be(image + 0x28, size, 4);
        put_be(image + 0x2c, shift, 4);
        put_be(image + 0x30, 8, 8);
        put_be(image + 0x40, size, 4);
        put_be(image + 0x44, BFS_MAGIC2, 4);
        put_be(image + 0x4c, 3, 4);
        put_be(image + 0x70, BFS_MAGIC3, 4);
        put_be(image + 0x78, 1, 2);
        put_be(image + 0x7a, 1, 2);

        uint8_t *dir = image + size;
        put_be(dir, BFS_INODE_MAGIC, 4);
        put_be(dir + 0x14, 0040755, 4);
        put_be(dir + 0x4c, 2, 2);
        put_be(dir + 0x4e, 1, 2);
        if (size == 1024) {
            put_be(dir + 0x54, 5, 2);
            put_be(dir + 0x56, 1, 2);
        }
        put_be(dir + 0xd0, 2048, 8);

        uint8_t *tree = image + 2 * size;
        put_be(tree, BFS_BTREE_MAGIC, 4);
        put_be(tree + 4, 1024, 4);
        put_be(tree + 8, 1, 4);
        put_be(tree + 16, 1024, 8);
        put_be(tree + 24, UINT64_MAX, 8);
        put_be(tree + 32, 2048, 8);
        uint8_t *leaf = size == 1024 ? image + 5 * size : tree + 1024;
        memset(leaf, 0xff, 24);
        put_be(leaf + 24, 1, 2);
        put_be(leaf + 26, 5, 2);
        memcpy(leaf + 28, "probe", 5);
        put_be(leaf + 40, 5, 2);
        put_be(leaf + 42, 3, 8);

        uint8_t *inode = image + 3 * size;
        put_be(inode, BFS_INODE_MAGIC, 4);
        put_be(inode + 0x14, 0100644, 4);
        put_be(inode + 0x4c, 6, 2);
        put_be(inode + 0x4e, 1, 2);
        put_be(inode + 0xd0, sizeof contents, 8);
        memcpy(image + 6 * size, contents, sizeof contents);

        bebox_disk disk;
        CHECK_INT(bebox_disk_open_memory(&disk, "setup.img", image, 8 * size), 0);
        bfs_volume volume;
        const int opened = bfs_open(&volume, &disk, 0);
        CHECK_INT(opened, BFS_OK);
        if (opened != BFS_OK) continue;
        CHECK_STR(volume.sb.name, "Setup");
        CHECK_INT(volume.sb.big_endian, 1);
        CHECK_INT(volume.sb.block_size, size);
        CHECK_INT(volume.sb.num_blocks, 8);
        CHECK_INT(bfs_run_to_block(&volume.sb, &volume.sb.root_dir), 1);
        int64_t block;
        CHECK_INT(bfs_resolve(&volume, "/missing", &block), BFS_ERR_NOT_FOUND);
        const int found = bfs_resolve(&volume, "probe", &block);
        CHECK_INT(found, BFS_OK);
        if (found != BFS_OK) continue;
        CHECK_INT(block, 3);
        bfs_inode file;
        CHECK_INT(bfs_inode_read(&volume, block, &file), BFS_OK);
        uint8_t copy[sizeof contents];
        uint32_t copied;
        CHECK_INT(bfs_read_file(&volume, &file, copy, sizeof copy, &copied), BFS_OK);
        CHECK_INT(copied, sizeof contents);
        CHECK(memcmp(copy, contents, sizeof copy) == 0);
    }
}

static int count_entry(void *context, const bfs_entry *entry)
{
    unsigned *total = context;
    ++*total;
    return 0;
}

static void test_large_directory(void)
{
    enum { BLOCK = 1024, LEAVES = 11, PER_LEAF = 50, TREE_BLOCKS = LEAVES + 2,
           DISK_BLOCKS = TREE_BLOCKS + 4 };
    uint8_t image[DISK_BLOCKS * BLOCK] = {0};
    put_be(image + 0x20, BFS_SUPER_MAGIC_BE, 4);
    put_be(image + 0x24, BFS_BYTE_ORDER_BE, 4);
    put_be(image + 0x28, BLOCK, 4);
    put_be(image + 0x2c, 10, 4);
    put_be(image + 0x30, DISK_BLOCKS, 8);
    put_be(image + 0x40, BLOCK, 4);
    put_be(image + 0x44, BFS_MAGIC2, 4);
    put_be(image + 0x4c, 5, 4);
    put_be(image + 0x70, BFS_MAGIC3, 4);
    put_be(image + 0x78, 1, 2);
    put_be(image + 0x7a, 1, 2);
    uint8_t *dir = image + BLOCK;
    put_be(dir, BFS_INODE_MAGIC, 4);
    put_be(dir + 0x14, 0040755, 4);
    put_be(dir + 0x4c, 2, 2);
    put_be(dir + 0x4e, TREE_BLOCKS, 2);
    put_be(dir + 0xd0, TREE_BLOCKS * BLOCK, 8);

    uint8_t *tree = image + 2 * BLOCK;
    put_be(tree, BFS_BTREE_MAGIC, 4);
    put_be(tree + 4, BLOCK, 4);
    put_be(tree + 8, 2, 4);
    put_be(tree + 16, BLOCK, 8);
    put_be(tree + 24, UINT64_MAX, 8);
    put_be(tree + 32, TREE_BLOCKS * BLOCK, 8);
    uint8_t *root = tree + BLOCK;
    memset(root, 0xff, 16);
    put_be(root + 16, (LEAVES + 1) * BLOCK, 8);
    put_be(root + 24, LEAVES - 1, 2);
    put_be(root + 26, 8 * (LEAVES - 1), 2);
    for (unsigned i = 0; i < LEAVES; ++i) {
        uint8_t *leaf = tree + (i + 2) * BLOCK;
        memset(leaf, 0xff, 24);
        if (i) put_be(leaf, (i + 1) * BLOCK, 8);
        if (i + 1 < LEAVES) put_be(leaf + 8, (i + 3) * BLOCK, 8);
        put_be(leaf + 24, PER_LEAF, 2);
        put_be(leaf + 26, PER_LEAF * 8, 2);
        const unsigned table = (28 + PER_LEAF * 8 + 7) & ~7u;
        for (unsigned j = 0; j < PER_LEAF; ++j) {
            char name[9];
            snprintf(name, sizeof name, "file%04u", i * PER_LEAF + j);
            memcpy(leaf + 28 + j * 8, name, 8);
            put_be(leaf + table + 2 * j, (j + 1) * 8, 2);
            put_be(leaf + table + 2 * PER_LEAF + 8 * j, i == LEAVES - 1 ? 16 : 15, 8);
            if (i + 1 < LEAVES && j + 1 == PER_LEAF) {
                memcpy(root + 28 + i * 8, name, 8);
                put_be(root + 112 + 2 * i, (i + 1) * 8, 2);
                put_be(root + 112 + 2 * (LEAVES - 1) + 8 * i, (i + 2) * BLOCK, 8);
            }
        }
    }
    bebox_disk disk;
    bfs_volume volume;
    CHECK_INT(bebox_disk_open_memory(&disk, "wide.img", image, sizeof image), 0);
    CHECK_INT(bfs_open(&volume, &disk, 0), BFS_OK);
    int64_t block = 0;
    CHECK_INT(bfs_resolve(&volume, "file0000", &block), BFS_OK);
    CHECK_INT(block, 15);
    CHECK_INT(bfs_resolve(&volume, "file0549", &block), BFS_OK);
    CHECK_INT(block, 16);
    CHECK_INT(bfs_resolve(&volume, "file0550", &block), BFS_ERR_NOT_FOUND);
    bfs_inode directory;
    CHECK_INT(bfs_inode_read(&volume, 1, &directory), BFS_OK);
    unsigned count = 0;
    CHECK_INT(bfs_walk_directory(&volume, &directory, count_entry, &count), 0);
    CHECK_INT(count, LEAVES * PER_LEAF);

    /* A malformed sibling cycle must fail without looping or repeating entries. */
    put_be(tree + (LEAVES + 1) * BLOCK + 8, 2 * BLOCK, 8);
    CHECK_INT(bfs_resolve(&volume, "file0550", &block), BFS_ERR_IO);
}

static void test_indirect_stream(void)
{
    enum { BLOCK = 1024, BLOCKS = 16 };
    uint8_t image[BLOCK * BLOCKS] = {0};
    put_be(image + 0x20, BFS_SUPER_MAGIC_BE, 4);
    put_be(image + 0x24, BFS_BYTE_ORDER_BE, 4);
    put_be(image + 0x28, BLOCK, 4);
    put_be(image + 0x2c, 10, 4);
    put_be(image + 0x30, BLOCKS, 8);
    put_be(image + 0x40, BLOCK, 4);
    put_be(image + 0x4c, 4, 4);
    uint8_t *inode = image + BLOCK;
    put_be(inode, BFS_INODE_MAGIC, 4);
    put_be(inode + 0x14, 0x81a4, 4);
    put_be(inode + 0x4c, 7, 2);
    put_be(inode + 0x4e, 1, 2);
    put_be(inode + 0xa8, BLOCK, 8);
    put_be(inode + 0xb4, 2, 2);
    put_be(inode + 0xb6, 1, 2);
    put_be(inode + 0xb8, BLOCK * 2, 8);
    put_be(inode + 0xc4, 3, 2);
    put_be(inode + 0xc6, 1, 2);
    put_be(inode + 0xc8, BLOCK * 6, 8);
    put_be(inode + 0xd0, BLOCK * 6, 8);
    put_be(image + BLOCK * 2 + 4, 5, 2);
    put_be(image + BLOCK * 2 + 6, 1, 2);
    put_be(image + BLOCK * 3 + 4, 4, 2);
    put_be(image + BLOCK * 3 + 6, 1, 2);
    put_be(image + BLOCK * 4 + 4, 8, 2);
    put_be(image + BLOCK * 4 + 6, 4, 2);
    memset(image + BLOCK * 7, 'A', BLOCK);
    memset(image + BLOCK * 5, 'B', BLOCK);
    memset(image + BLOCK * 8, 'C', BLOCK * 4);

    bebox_disk disk;
    CHECK_INT(bebox_disk_open_memory(&disk, "fragmented.img", image, sizeof image), 0);
    bfs_volume volume;
    CHECK_INT(bfs_open(&volume, &disk, 0), BFS_OK);
    bfs_inode file;
    CHECK_INT(bfs_inode_read(&volume, 1, &file), BFS_OK);
    uint8_t copy[BLOCK * 6] = {0};
    uint32_t got;
    CHECK_INT(bfs_read_file(&volume, &file, copy, sizeof copy, &got), BFS_OK);
    CHECK_INT(got, sizeof copy);
    CHECK(memcmp(copy, image + BLOCK * 7, BLOCK) == 0);
    CHECK(memcmp(copy + BLOCK, image + BLOCK * 5, BLOCK) == 0);
    CHECK(memcmp(copy + BLOCK * 2, image + BLOCK * 8, BLOCK * 4) == 0);
}

int main(void)
{
    test_invalid_volume();
    test_format_block_sizes();
    test_indirect_stream();
    test_large_directory();

    printf("test_bfs: %d checks, %d failed\n", g_checks, g_fail);
    if (g_fail == 0) {
        printf("test_bfs: all checks passed\n");
    }
    return g_fail == 0 ? 0 : 1;
}
