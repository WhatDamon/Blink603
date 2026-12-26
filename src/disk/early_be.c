#include "disk/early_be.h"
#include "disk/export.h"

#include <string.h>

enum { SECTOR = 512, DIRECTORY_SECTORS = 16, ENTRY_BYTES = 128, NAME_BYTES = 64 };

typedef struct {
    bebox_disk *disk;
    uint32_t sectors;
} volume;

typedef struct {
    uint32_t first, count, type, size;
} entry;

static uint32_t word(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int read_bytes(volume *v, uint32_t sector, uint8_t *data, size_t size)
{
    return sector && sector < v->sectors && size <= (uint64_t)(v->sectors - sector) * SECTOR &&
           bebox_disk_read_at(v->disk, (uint64_t)sector * SECTOR, data, size) == (int64_t)size;
}

/* Directory and map chains must terminate, even on a corrupt image. */
static int directory(volume *v, uint32_t sector, const char *name, size_t length, entry *out)
{
    uint8_t block[DIRECTORY_SECTORS * SECTOR];
    uint32_t anchor = sector;
    for (unsigned index = 1; sector; ++index) {
        if (index > 4096 || !read_bytes(v, sector, block, sizeof block)) return 0;
        for (unsigned i = 64; i + ENTRY_BYTES <= sizeof block; i += ENTRY_BYTES) {
            const uint8_t *raw = block + i;
            if (!raw[0] || !word(raw + 64)) continue;
            entry item = {word(raw + 64), word(raw + 68), word(raw + 72), word(raw + 84)};
            if (!name) {
                printf("%c %10u  %.*s\n", item.type == UINT32_MAX ? 'd' : '-', item.size,
                       NAME_BYTES, (const char *)raw);
            } else if (length <= NAME_BYTES && (length == NAME_BYTES || !raw[length]) &&
                       !memcmp(raw, name, length)) {
                *out = item;
                return 1;
            }
        }
        sector = word(block);
        if (sector == anchor) return 0;
        if (!(index & (index - 1))) anchor = sector;
    }
    return !name;
}

static int extent(volume *v, FILE *output, uint32_t sector, uint32_t count, uint32_t *remaining)
{
    uint8_t buf[32768];
    while (count && *remaining) {
        unsigned batch = count < sizeof buf / SECTOR ? count : sizeof buf / SECTOR;
        unsigned size = batch * SECTOR;
        if (size > *remaining) size = *remaining;
        if (!read_bytes(v, sector, buf, size) || fwrite(buf, 1, size, output) != size) return 0;
        *remaining -= size;
        count -= batch;
        sector += batch;
    }
    return 1;
}

static int extract(volume *v, const entry *item, FILE *output)
{
    uint32_t left = item->size;
    if (left > (uint64_t)v->sectors * SECTOR) return 0;
    if (item->first & 0x80000000u)
        return extent(v, output, item->first & 0x7fffffffu, item->count, &left) && !left;

    uint32_t sector = item->first;
    for (unsigned i = 0; left && sector; ++i) {
        uint8_t map[SECTOR];
        if (i >= 65536 || !read_bytes(v, sector, map, sizeof map) ||
            word(map + 4) != (item->size - left) / SECTOR) return 0;
        for (unsigned j = 8; j < sizeof map && left; j += 8) {
            uint32_t start = word(map + j);
            if (start == UINT32_MAX) break;
            if (!extent(v, output, start, word(map + j + 4), &left)) return 0;
        }
        sector = word(map);
    }
    return !left;
}

int early_be_export(bebox_disk *disk, const char *image, const char *path, const char *destination)
{
    uint8_t header[SECTOR];
    if (bebox_disk_read_at(disk, 0, header, sizeof header) != sizeof header ||
        (word(header) != 0x20000 && word(header) != 0x30000) || word(header + 24) != SECTOR)
        return -1;

    const uint64_t available = bebox_disk_logical_size(disk) / SECTOR;
    volume v = {disk, word(header + 20)};
    if (v.sectors > available) v.sectors = (uint32_t)available;
    entry current = {.first = word(header + 16), .type = UINT32_MAX};
    printf("volume '%.32s': Be file system version %u\n", (const char *)header + 44, word(header) >> 16);
    const char *p = path;
    while (*p) {
        if (*p == '/') { ++p; continue; }
        size_t length = strcspn(p, "/");
        if (current.type != UINT32_MAX || !directory(&v, current.first, p, length, &current)) {
            fprintf(stderr, "%s: not found or invalid directory\n", path);
            return 1;
        }
        p += length;
    }
    if (!destination) {
        if (current.type == UINT32_MAX) return !directory(&v, current.first, NULL, 0, NULL);
        printf("%s: file of %u bytes\n", path, current.size);
        return 0;
    }
    bebox_disk_export output;
    if (current.type != UINT32_MAX && bebox_disk_export_open(&output, disk, image, destination) == 0) {
        int ok = extract(&v, &current, output.file);
        if (bebox_disk_export_close(&output, disk, image, ok) == 0) {
            printf("%u bytes written to %s\n", current.size, destination);
            return 0;
        }
    }
    fprintf(stderr, "cannot extract %s to %s\n", path, destination);
    return 1;
}
