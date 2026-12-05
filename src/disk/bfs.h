/* Read-only Be File System reader. */
#ifndef BEBUX_DISK_BFS_H
#define BEBUX_DISK_BFS_H

#include <stdint.h>
#include <stdio.h>

#include "disk/disk.h"

/* Superblock magic and byte-order markers. */
#define BFS_SUPER_MAGIC_BE 0x42465331u /* 'BFS1' in a big-endian volume. */
#define BFS_BYTE_ORDER_BE 0x42494745u /* 'BIGE' */
#define BFS_BYTE_ORDER_LE 0x45474942u /* 'EGIB' */
#define BFS_NAME_LEN 32
#define BFS_MAGIC2 0xdd121031u
#define BFS_MAGIC3 0x15b6830eu
#define BFS_INODE_MAGIC 0x3bbe0ad9u
#define BFS_BTREE_MAGIC 0x69f6c2e8u

/* Superblock field offsets. */
#define BFS_SB_NAME 0x00       /* 32-byte fixed-width name. The field can lack a NUL terminator. */
#define BFS_SB_MAGIC 0x20      /* 'BFS1' */
#define BFS_SB_BYTE_ORDER 0x24 /* 'BIGE' */
#define BFS_SB_BLOCK_SIZE 0x28
#define BFS_SB_BLOCK_SHIFT 0x2c
#define BFS_SB_NUM_BLOCKS 0x30 /* i64 */
#define BFS_SB_USED_BLOCKS 0x38
#define BFS_SB_INODE_SIZE 0x40
#define BFS_SB_MAGIC2_OFF 0x44
#define BFS_SB_BLOCKS_PER_AG 0x48
#define BFS_SB_AG_SHIFT 0x4c
#define BFS_SB_NUM_AGS 0x50
#define BFS_SB_FLAGS 0x54
#define BFS_SB_LOG_BLOCKS 0x58
#define BFS_SB_LOG_START 0x60
#define BFS_SB_LOG_END 0x68
#define BFS_SB_MAGIC3_OFF 0x70
#define BFS_SB_ROOT_DIR 0x74

/* On-disk inode field offsets. */
#define BFS_INODE_MODE_OFF 0x14 /* BeOS R4.5.2 stores uid/gid before mode, placing mode at 0x14. */
#define BFS_INODE_SIZE_OFF 0xd0 /* 64-bit stream size */
#define BFS_INODE_DATA_OFF 0x48 /* Twelve eight-byte direct block runs. */
#define BFS_INODE_DATA_RUNS 12

#define BFS_BTREE_KEY_LENGTH_OFF 0x14
#define BFS_BTREE_HDR_SIZE 0x18       /* magic/key_length/left/right/overflow */

#define BFS_BLOCK_MAX 2048
#define BFS_MAX_ENTS 512

/* Directory entry type characters for the command-line listing. */
#define BFS_CHR_DIR 'd'
#define BFS_CHR_LINK 'l'
#define BFS_CHR_FILE '-'
#define BFS_CHR_BAD '?'

/* Big-endian block_run layout: i32 ag, u16 start, u16 len. */
typedef struct bfs_block_run {
    int32_t ag;
    uint16_t start;
    uint16_t len;
} bfs_block_run;

typedef struct bfs_super {
    char name[BFS_NAME_LEN + 1];
    int big_endian;
    uint32_t block_size;
    uint32_t block_shift;
    int64_t num_blocks;
    int64_t used_blocks;
    uint32_t inode_size;
    int32_t ag_shift;
    int32_t num_ags;
    bfs_block_run root_dir;
} bfs_super;

typedef struct bfs_inode {
    int64_t block;
    int64_t inode_num;  /* The inode number is its block number in BeOS R4.5.2. */
    uint32_t mode;
    uint32_t size;
    bfs_block_run runs[BFS_INODE_DATA_RUNS];
    bfs_block_run indirect, double_indirect;
    int nruns;
} bfs_inode;

typedef struct bfs_entry {
    char name[256];
    int64_t inode_num;
    int64_t offset;
    char chr; /* 'd' / 'l' / '-' */
    int64_t size; /* Read from the inode because directory entries omit the size. */
} bfs_entry;

typedef struct bfs_volume {
    bebox_disk *disk;
    bfs_super sb;
    uint64_t volume_offset; /* Byte address of the start of the volume. */
    uint64_t volume_bytes;
    uint32_t partition_id;  /* Zero-based slot in the guest-visible map. */
    int found_by_optical_scan;
    char err[256];
} bfs_volume;

enum bfs_status {
    BFS_OK = 0,
    BFS_ERR_NO_VOLUME = -1, /* 'no BFS volume in %s' */
    BFS_ERR_SMALL = -2,
    BFS_ERR_MAGIC = -3,
    BFS_ERR_ENDIAN = -4,
    BFS_ERR_NOT_FOUND = -5, /* '%s: not found' */
    BFS_ERR_NOT_DIR = -6,
    BFS_ERR_IO = -7,
    BFS_ERR_TOO_DEEP = -8
};

int bfs_open(bfs_volume *vol, bebox_disk *disk, int64_t volume_offset);
int bfs_open_volume(bfs_volume *vol, bebox_disk *disk, unsigned index);
int bfs_find_boot(bfs_volume *vol, bebox_disk *disk, bfs_inode *kernel);
int bfs_check_file_data(bfs_volume *vol, const bfs_inode *ino);
/* Visit directory entries in leaf order. Return 1 if the visitor stops,
 * 0 after the last leaf or -1 for an unreadable tree. */
typedef int (*bfs_entry_visitor)(void *context, const bfs_entry *entry);
int bfs_walk_directory(bfs_volume *vol, const bfs_inode *dir,
                       bfs_entry_visitor visit, void *context);
void bfs_dump_volume(const bfs_volume *vol, char *out, size_t out_len);
/* Resolve a path from the root, with or without a leading slash.
 * A '.' component is skipped. A '..' component resets the lookup to the root. */
int bfs_resolve(bfs_volume *vol, const char *path, int64_t *out_inode);
/* Look up a name in a directory. Return BFS_ERR_NOT_FOUND if absent. */
int bfs_lookup(bfs_volume *vol, int64_t dir_inode, const char *name,
               bfs_entry *out);
/* Read file data and return the byte count in got, which may be smaller than size. */
int bfs_read_file(bfs_volume *vol, const bfs_inode *ino, void *buf,
                  uint32_t buf_len, uint32_t *got);

/* On-disk parsing helpers. */
void bfs_super_parse(const void *block0, bfs_super *out);
int bfs_inode_read(bfs_volume *vol, int64_t block, bfs_inode *out);
int64_t bfs_run_to_block(const bfs_super *sb, const bfs_block_run *run);
/* Parse a directory B+ tree leaf and return the entry count, or -1 on error. */
int bfs_node_parse(const void *node, bfs_entry *ents, int max_ents);
void bfs_dump_super(const bfs_super *sb, char *out, size_t out_len);

#endif /* BEBUX_DISK_BFS_H */
