/* Read-only PowerPC BFS support for HLE and the host image commands.
 * Volume blocks and directory B+ tree nodes have independent sizes. */
#include "disk/bfs.h"

#include <stdlib.h>
#include <string.h>

#define BFS_MAX_BLOCK 4096
#define BFS_TREE_HEADER_SIZE 40u
#define BFS_NODE_HEADER_SIZE 28u

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int64_t be64s(const uint8_t *p)
{
    return (int64_t)(((uint64_t)be32(p) << 32) | (uint64_t)be32(p + 4));
}

static bfs_block_run decode_run(const uint8_t *p)
{
    return (bfs_block_run){(int32_t)be32(p), be16(p + 4), be16(p + 6)};
}

/* BFS block numbers are relative to the start of the selected volume. */
static int blk_read(bfs_volume *vol, int64_t blk, void *buf)
{
    const uint32_t size = vol->sb.block_size;
    if (!size || size > BFS_MAX_BLOCK || blk < 0 || (uint64_t)blk >= vol->volume_bytes / size)
        return -1;
    const uint64_t offset = vol->volume_offset + (uint64_t)blk * size;
    return bebox_disk_read_at(vol->disk, offset, buf, size) == size ? 0 : -1;
}

void bfs_super_parse(const void *block0, bfs_super *out)
{
    const uint8_t *b = (const uint8_t *)block0;

    memset(out, 0, sizeof *out);
    memcpy(out->name, b + BFS_SB_NAME, BFS_NAME_LEN);
    out->name[BFS_NAME_LEN] = '\0';
    out->big_endian = (be32(b + BFS_SB_BYTE_ORDER) == BFS_BYTE_ORDER_BE);
    out->block_size = be32(b + BFS_SB_BLOCK_SIZE);
    out->block_shift = be32(b + BFS_SB_BLOCK_SHIFT);
    out->num_blocks = be64s(b + BFS_SB_NUM_BLOCKS);
    out->used_blocks = be64s(b + BFS_SB_USED_BLOCKS);
    out->inode_size = be32(b + BFS_SB_INODE_SIZE);
    out->ag_shift = (int32_t)be32(b + BFS_SB_AG_SHIFT);
    out->num_ags = (int32_t)be32(b + BFS_SB_NUM_AGS);
    out->root_dir = decode_run(b + BFS_SB_ROOT_DIR);
}

int64_t bfs_run_to_block(const bfs_super *sb, const bfs_block_run *run)
{
    if (run->ag < 0 || sb->ag_shift < 0 || sb->ag_shift > 31) return -1;
    return (int64_t)run->ag * (INT64_C(1) << sb->ag_shift) + (uint16_t)run->start;
}

int bfs_inode_read(bfs_volume *vol, int64_t block, bfs_inode *out)
{
    uint8_t blk[BFS_MAX_BLOCK];

    memset(out, 0, sizeof *out);
    out->block = block;
    if (blk_read(vol, block, blk) != 0) {
        snprintf(vol->err, sizeof vol->err, "cannot read inode at block %lld",
                 (long long)block);
        return BFS_ERR_IO;
    }
    if (be32(blk) != BFS_INODE_MAGIC) {
        snprintf(vol->err, sizeof vol->err,
                 "block %lld is not an inode (magic %08x)", (long long)block,
                 be32(blk));
        return BFS_ERR_MAGIC;
    }

    out->inode_num = block;
    out->mode = be32(blk + BFS_INODE_MODE_OFF);
    /* Inline symbolic links occupy the data stream's storage. */
    if ((out->mode & 0xf000u) == 0xa000u && !(be32(blk + 0x18) & 0x40u))
        return BFS_OK;
    const int64_t size = be64s(blk + BFS_INODE_SIZE_OFF);
    if (size < 0 || size > UINT32_MAX) {
        snprintf(vol->err, sizeof vol->err, "unsupported size of inode at block %lld",
                 (long long)block);
        return BFS_ERR_IO;
    }
    out->size = (uint32_t)size;

    out->nruns = 0;
    for (int i = 0; i < BFS_INODE_DATA_RUNS; i++) {
        const uint8_t *p = blk + BFS_INODE_DATA_OFF + i * 8;
        const bfs_block_run r = decode_run(p);
        if (!r.len) {
            continue;
        }
        out->runs[out->nruns++] = r;
    }
    out->indirect = decode_run(blk + 0xb0);
    out->double_indirect = decode_run(blk + 0xc0);
    return BFS_OK;
}

static int open_extent(bfs_volume *vol, bebox_disk *disk, uint64_t offset, uint64_t length)
{
    *vol = (bfs_volume){.disk = disk, .volume_offset = offset, .volume_bytes = length};
    uint8_t sector[512];
    if (length < sizeof sector) {
        snprintf(vol->err, sizeof vol->err, "cannot read the volume header");
        return BFS_ERR_IO;
    }

    /* The superblock can follow a 512-byte boot sector. Its location
     * does not change the base used for the filesystem's block numbers. */
    for (unsigned skip = 0; skip <= sizeof sector; skip += sizeof sector) {
        if (skip + sizeof sector > length ||
            bebox_disk_read_at(disk, offset + skip, sector, sizeof sector) != sizeof sector)
            break;
        if (be32(sector + BFS_SB_MAGIC) != BFS_SUPER_MAGIC_BE) continue;

        bfs_super_parse(sector, &vol->sb);
        if (!vol->sb.big_endian) {
            snprintf(vol->err, sizeof vol->err, "little-endian BFS volume is not supported yet");
            return BFS_ERR_ENDIAN;
        }
        if (vol->sb.block_shift < 10 || vol->sb.block_shift > 12 ||
            vol->sb.block_size != (1u << vol->sb.block_shift) || vol->sb.ag_shift < 0 ||
            vol->sb.ag_shift > 31 || vol->sb.num_blocks <= 0 ||
            (uint64_t)vol->sb.num_blocks > length / vol->sb.block_size) {
            snprintf(vol->err, sizeof vol->err, "invalid or unsupported BFS layout");
            return BFS_ERR_IO;
        }
        vol->volume_bytes = (uint64_t)vol->sb.num_blocks * vol->sb.block_size;
        return BFS_OK;
    }
    snprintf(vol->err, sizeof vol->err, "no BFS volume");
    return BFS_ERR_NO_VOLUME;
}

int bfs_open(bfs_volume *vol, bebox_disk *disk, int64_t volume_offset)
{
    const uint64_t available = bebox_disk_logical_size(disk);
    if (volume_offset < 0 || (uint64_t)volume_offset > available)
        return open_extent(vol, disk, 0, 0);
    return open_extent(vol, disk, (uint64_t)volume_offset, available - (uint64_t)volume_offset);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int select_extent(bfs_volume *vol, bebox_disk *disk, unsigned *index,
                         uint64_t offset, uint64_t length, unsigned partition_id)
{
    const uint64_t available = bebox_disk_logical_size(disk);
    if (!offset || offset >= available || length > available - offset) return 0;
    if (open_extent(vol, disk, offset, length) != BFS_OK) return 0;
    if (*index == 0) {
        vol->partition_id = partition_id;
        return 1;
    }
    --*index;
    return 0;
}

/* Some optical images contain a BFS volume without a partition entry.
 * Scan on 512-byte boundaries in batches, and confirm the entire superblock
 * before accepting a candidate. Keep numbered partitions authoritative. */
static int scan_optical_volume(bfs_volume *vol, bebox_disk *disk, unsigned index)
{
    uint8_t buffer[65536];
    const uint64_t size = bebox_disk_logical_size(disk);
    uint64_t offset = 0;
    while (offset < size) {
        const uint64_t remaining = size - offset;
        const size_t count = remaining < sizeof buffer ? (size_t)remaining : sizeof buffer;
        if (bebox_disk_read_at(disk, offset, buffer, count) != (int64_t)count) break;
        for (size_t sector = 0; sector + 512 <= count; sector += 512) {
            const uint8_t *header = buffer + sector;
            if (be32(header + BFS_SB_MAGIC) != BFS_SUPER_MAGIC_BE ||
                be32(header + BFS_SB_MAGIC2_OFF) != BFS_MAGIC2 ||
                be32(header + BFS_SB_MAGIC3_OFF) != BFS_MAGIC3) continue;
            const uint64_t start = offset + sector;
            if (select_extent(vol, disk, &index, start, size - start, 0)) {
                vol->found_by_optical_scan = 1;
                return BFS_OK;
            }
        }
        offset += count;
    }
    return BFS_ERR_NO_VOLUME;
}

int bfs_open_volume(bfs_volume *vol, bebox_disk *disk, unsigned index)
{
    const unsigned requested = index;
    const int raw = bfs_open(vol, disk, 0);
    if (raw == BFS_OK) {
        if (!index) return BFS_OK;
        --index;
    }
    if (raw == BFS_ERR_ENDIAN && index == 0) return raw;

    uint8_t sector[512];
    if (bebox_disk_read_at(disk, 0, sector, sizeof sector) == sizeof sector) {
        if (sector[510] == 0x55 && sector[511] == 0xaa) {
            for (unsigned i = 0; i < 4; i++) {
                const uint8_t *entry = sector + 446 + 16 * i;
                if (entry[4] == 0xeb && select_extent(vol, disk, &index,
                    (uint64_t)le32(entry + 8) * 512, (uint64_t)le32(entry + 12) * 512, i))
                    return BFS_OK;
            }
        }
        if (be16(sector) == 0x4552) {
            const unsigned stride = be16(sector + 2) < 512 ? 512 : be16(sector + 2);
            unsigned entries = 63;
            for (unsigned i = 1; i <= entries; i++) {
                if (bebox_disk_read_at(disk, (uint64_t)i * stride, sector, sizeof sector) != sizeof sector ||
                    be16(sector) != 0x504d) break;
                const uint32_t map_size = be32(sector + 4);
                if (map_size < entries) entries = map_size;
                if (i <= entries && !memcmp(sector + 48, "Be_BFS", sizeof "Be_BFS") &&
                    select_extent(vol, disk, &index, (uint64_t)be32(sector + 8) * stride,
                                  (uint64_t)be32(sector + 12) * stride, i - 1))
                    return BFS_OK;
            }
        }
    }
    if (disk->kind == BEBOX_MEDIA_CDROM && index == requested &&
        scan_optical_volume(vol, disk, requested) == BFS_OK) return BFS_OK;
    snprintf(vol->err, sizeof vol->err, "no BFS volume");
    return BFS_ERR_NO_VOLUME;
}

int bfs_find_boot(bfs_volume *vol, bebox_disk *disk, bfs_inode *kernel)
{
    for (unsigned index = 0; index < 4; ++index) {
        const int status = bfs_open_volume(vol, disk, index);
        if (status != BFS_OK) return status;
        int64_t inode;
        if (bfs_resolve(vol, "beos/system/kernel_joe", &inode) == BFS_OK &&
            bfs_inode_read(vol, inode, kernel) == BFS_OK && kernel->size &&
            (kernel->mode & 0xf000u) == 0x8000u) return BFS_OK;
    }
    return BFS_ERR_NOT_FOUND;
}

typedef struct {
    uint64_t skip;
    uint8_t *dest;
    size_t remaining;
} bfs_read_cursor;

static int64_t checked_run_start(const bfs_volume *vol, const bfs_block_run *run)
{
    const int64_t first = bfs_run_to_block(&vol->sb, run);
    const uint64_t blocks = vol->volume_bytes / vol->sb.block_size;
    if (first < 0 || (uint64_t)first >= blocks || run->len > blocks - (uint64_t)first)
        return -1;
    return first;
}

static int read_run(bfs_volume *vol, const bfs_block_run *run, bfs_read_cursor *cursor)
{
    const uint64_t size = (uint64_t)run->len * vol->sb.block_size;
    const int64_t first = checked_run_start(vol, run);
    if (first < 0) return BFS_ERR_IO;
    if (cursor->skip >= size) {
        cursor->skip -= size;
        return BFS_OK;
    }
    const uint64_t available = size - cursor->skip;
    const size_t take = available < cursor->remaining ? (size_t)available : cursor->remaining;
    const uint64_t offset = (uint64_t)first * vol->sb.block_size + cursor->skip;
    if (bebox_disk_read_at(vol->disk, vol->volume_offset + offset, cursor->dest, take) !=
        (int64_t)take) return BFS_ERR_IO;
    cursor->dest += take;
    cursor->remaining -= take;
    cursor->skip = 0;
    return BFS_OK;
}

static int read_run_table(bfs_volume *vol, const bfs_block_run *table, unsigned levels,
                          bfs_read_cursor *cursor)
{
    if (!table->len) return BFS_OK;
    const int64_t first = checked_run_start(vol, table);
    if (first < 0) return BFS_ERR_IO;
    uint8_t block[BFS_MAX_BLOCK];
    for (unsigned b = 0; b < table->len && cursor->remaining; ++b) {
        if (blk_read(vol, first + b, block) != 0) return BFS_ERR_IO;
        for (unsigned off = 0; off < vol->sb.block_size && cursor->remaining; off += 8) {
            const bfs_block_run run = decode_run(block + off);
            if (!run.len) return BFS_OK;
            const int result = levels == 1 ? read_run(vol, &run, cursor) :
                                             read_run_table(vol, &run, levels - 1, cursor);
            if (result != BFS_OK) return result;
        }
    }
    return BFS_OK;
}

/* Directory nodes use the same byte stream as regular files. */
static int read_stream(bfs_volume *vol, const bfs_inode *ino, uint64_t offset,
                       uint8_t *dest, size_t length)
{
    if (offset > ino->size || length > ino->size - offset || !vol->sb.block_size)
        return BFS_ERR_IO;
    bfs_read_cursor cursor = {.skip = offset, .dest = dest, .remaining = length};
    for (int i = 0; i < ino->nruns && cursor.remaining; ++i)
        if (read_run(vol, &ino->runs[i], &cursor) != BFS_OK) return BFS_ERR_IO;
    if (cursor.remaining && read_run_table(vol, &ino->indirect, 1, &cursor) != BFS_OK)
        return BFS_ERR_IO;
    if (cursor.remaining && read_run_table(vol, &ino->double_indirect, 2, &cursor) != BFS_OK)
        return BFS_ERR_IO;
    return cursor.remaining ? BFS_ERR_IO : BFS_OK;
}

static int node_tables(const uint8_t *node, uint32_t size,
                       const uint8_t **ends, const uint8_t **values)
{
    if (size < BFS_NODE_HEADER_SIZE) return -1;
    const unsigned count = be16(node + 24);
    const unsigned keys = be16(node + 26);
    const unsigned table = (BFS_NODE_HEADER_SIZE + keys + 7u) & ~7u;
    if (table > size || count > (size - table) / 10u) return -1;
    *ends = node + table;
    *values = *ends + 2 * count;
    return (int)count;
}

static int visit_leaf(const uint8_t *node, uint32_t size, bfs_entry_visitor visit, void *context)
{
    const uint8_t *ends, *values;
    const int count = node_tables(node, size, &ends, &values);
    if (count < 0 || be64s(node + 16) != -1) return -1;
    const unsigned keys = be16(node + 26);
    unsigned prev = 0;
    int stopped = 0;
    for (int i = 0; i < count; ++i) {
        const unsigned end = be16(ends + 2 * i);
        bfs_entry entry = {0};
        if (end <= prev || end > keys || end - prev >= sizeof entry.name) return -1;
        if (!stopped) {
            memcpy(entry.name, node + BFS_NODE_HEADER_SIZE + prev, end - prev);
            entry.inode_num = be64s(values + 8 * i);
            stopped = visit(context, &entry) != 0;
        }
        prev = end;
    }
    return prev == keys ? stopped : -1;
}

struct leaf_entries {
    bfs_entry *entries;
    int count, capacity;
};

static int collect_entry(void *context, const bfs_entry *entry)
{
    struct leaf_entries *result = context;
    if (result->count == result->capacity) return 1;
    result->entries[result->count++] = *entry;
    return 0;
}

int bfs_node_parse(const void *node, bfs_entry *ents, int max_ents)
{
    /* Convenience for a header and its first leaf in the same buffer. */
    const uint8_t *data = node;
    const uint32_t size = be32(data + 4);
    const int64_t root = be64s(data + 16);
    if (be32(data) != BFS_BTREE_MAGIC || root < BFS_TREE_HEADER_SIZE ||
        root > BFS_BLOCK_MAX || size > (uint64_t)BFS_BLOCK_MAX - root) return -1;
    if (max_ents < 0) return -1;
    struct leaf_entries result = {ents, 0, max_ents};
    return visit_leaf(data + root, size, collect_entry, &result) == 0 ? result.count : -1;
}

int bfs_walk_directory(bfs_volume *vol, const bfs_inode *dir,
                       bfs_entry_visitor visit, void *context)
{
    uint8_t node[BFS_MAX_BLOCK];
    if (read_stream(vol, dir, 0, node, BFS_TREE_HEADER_SIZE) != BFS_OK ||
        be32(node) != BFS_BTREE_MAGIC) return -1;

    const uint32_t size = be32(node + 4);
    int64_t offset = be64s(node + 16);
    if (size < BFS_NODE_HEADER_SIZE || size > sizeof node) return -1;
    unsigned depth = 0;
    unsigned leaves = 0;
    int64_t previous_leaf = -1;
    do {
        if (offset < size || offset % size ||
            read_stream(vol, dir, (uint64_t)offset, node, size) != BFS_OK) return -1;
        const int64_t overflow = be64s(node + 16);
        if (overflow != -1) {
            const uint8_t *ends, *values;
            const int count = node_tables(node, size, &ends, &values);
            if (leaves || ++depth > 32 || count < 0) return -1;
            offset = count ? be64s(values) : overflow;
            continue;
        }

        if (++leaves >= dir->size / size) return -1;
        if (be64s(node) != previous_leaf) return -1;
        const int result = visit_leaf(node, size, visit, context);
        if (result) return result;
        previous_leaf = offset;
        offset = be64s(node + 8);
    } while (offset != -1);
    return 0;
}

struct lookup_entry {
    const char *name;
    bfs_entry *out;
};

static int find_entry(void *context, const bfs_entry *entry)
{
    struct lookup_entry *query = context;
    if (strcmp(entry->name, query->name) != 0) return 0;
    *query->out = *entry;
    return 1;
}

int bfs_lookup(bfs_volume *vol, int64_t dir_inode, const char *name,
               bfs_entry *out)
{
    bfs_inode dir;
    int rc = bfs_inode_read(vol, dir_inode, &dir);

    if (rc != BFS_OK) {
        return rc;
    }
    if ((dir.mode & 0xf000u) != 0x4000u) {
        snprintf(vol->err, sizeof vol->err, "not a directory");
        return BFS_ERR_NOT_DIR;
    }
    struct lookup_entry query = {name, out};
    const int result = bfs_walk_directory(vol, &dir, find_entry, &query);
    if (result < 0) {
        snprintf(vol->err, sizeof vol->err, "bad B+ tree node");
        return BFS_ERR_IO;
    }
    return result ? BFS_OK : BFS_ERR_NOT_FOUND;
}

int bfs_resolve(bfs_volume *vol, const char *path, int64_t *out_inode)
{
    int64_t cur = (int64_t)bfs_run_to_block(&vol->sb, &vol->sb.root_dir);
    char buf[1024];
    int64_t parents[sizeof buf / 2];
    size_t depth = 0;
    char *save = NULL;
    char *tok;

    while (*path == '/') {
        path++;
    }
    if (*path == '\0') {
        *out_inode = cur;
        return BFS_OK;
    }
    if (strlen(path) >= sizeof buf) {
        snprintf(vol->err, sizeof vol->err, "path too long");
        return BFS_ERR_IO;
    }
    strcpy(buf, path);

    for (tok = strtok_r(buf, "/", &save); tok != NULL;
         tok = strtok_r(NULL, "/", &save)) {
        bfs_entry e;
        int rc;
        const int parent = strcmp(tok, "..") == 0;
        if (parent || strcmp(tok, ".") == 0) {
            bfs_inode dir;
            rc = bfs_inode_read(vol, cur, &dir);
            if (rc != BFS_OK) return rc;
            if ((dir.mode & 0xf000u) != 0x4000u) {
                snprintf(vol->err, sizeof vol->err, "not a directory");
                return BFS_ERR_NOT_DIR;
            }
            if (parent && depth) cur = parents[--depth];
            continue;
        }
        rc = bfs_lookup(vol, cur, tok, &e);
        if (rc != BFS_OK) {
            if (rc == BFS_ERR_NOT_FOUND) {
                snprintf(vol->err, sizeof vol->err, "%s: not found", path);
            }
            return rc;
        }
        parents[depth++] = cur;
        cur = e.inode_num;
    }
    *out_inode = cur;
    return BFS_OK;
}

int bfs_check_file_data(bfs_volume *vol, const bfs_inode *ino)
{
    uint8_t buffer[65536];
    for (uint64_t offset = 0; offset < ino->size; offset += sizeof buffer) {
        const uint64_t remaining = ino->size - offset;
        const size_t length = remaining < sizeof buffer ? (size_t)remaining : sizeof buffer;
        const int result = read_stream(vol, ino, offset, buffer, length);
        if (result != BFS_OK) return result;
    }
    return BFS_OK;
}

int bfs_read_file(bfs_volume *vol, const bfs_inode *ino, void *buf,
                  uint32_t buf_len, uint32_t *got)
{
    const uint32_t length = ino->size < buf_len ? ino->size : buf_len;
    *got = 0;
    if (read_stream(vol, ino, 0, buf, length) != BFS_OK) {
        snprintf(vol->err, sizeof vol->err, "cannot read data of inode at block %lld",
                 (long long)ino->inode_num);
        return BFS_ERR_IO;
    }
    *got = length;
    return BFS_OK;
}

void bfs_dump_super(const bfs_super *sb, char *out, size_t out_len)
{
    snprintf(out, out_len, "volume '%s': %s-endian, %lld blocks of %u bytes, "
                           "at byte 0 of the disk",
             sb->name, sb->big_endian ? "big" : "little",
             (long long)sb->num_blocks, sb->block_size);
}

void bfs_dump_volume(const bfs_volume *vol, char *out, size_t out_len)
{
    const bfs_super *sb = &vol->sb;
    snprintf(out, out_len, "volume '%s': %s-endian, %lld blocks of %u bytes, "
                           "at byte %llu of the disk",
             sb->name, sb->big_endian ? "big" : "little",
             (long long)sb->num_blocks, sb->block_size, (unsigned long long)vol->volume_offset);
}
