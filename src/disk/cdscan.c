#include "disk/cdscan.h"
#include "disk/disk.h"
#include "core/pef_unpack.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { SECTOR_BYTES = 512, SCAN_BYTES = 65536, PEF_LOOKAHEAD = 488 };

static void report_cd(FILE *out, const char *path, const bebox_disk *disk)
{
    fprintf(out, "cd: %s: %llu blocks of 2048 bytes (%u byte sectors, data at +%u)\n",
            path, (unsigned long long)disk->blocks, disk->sector_bytes, disk->data_offset);
}

static int same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

/* Check the opened output against the track and CUE before truncating it. */
static FILE *open_extraction_output(const char *destination, const char *image, FILE *track)
{
    const int fd = open(destination, O_WRONLY | O_CREAT, 0666);
    if (fd < 0) return NULL;
    struct stat output, input, manifest;
    if (fstat(fd, &output) == 0 && fstat(fileno(track), &input) == 0 &&
        !same_file(&output, &input) &&
        !(stat(image, &manifest) == 0 && same_file(&output, &manifest)) &&
        (!S_ISREG(output.st_mode) || ftruncate(fd, 0) == 0)) {
        FILE *file = fdopen(fd, "wb");
        if (file) return file;
    }
    close(fd);
    return NULL;
}

int bebox_cdextract(const char *path, uint32_t first, uint32_t count,
                    const char *destination, FILE *report)
{
    bebox_disk disk = {0};
    FILE *output = NULL;
    if (bebox_disk_open_cd(&disk, path) == 0) {
        report_cd(report, path, &disk);
        output = open_extraction_output(destination, path, disk.fh);
    }
    if (!output) {
        fprintf(stderr, "cannot open %s or %s\n", path, destination);
        bebox_disk_close(&disk);
        return -1;
    }

    const uint64_t limit = disk.blocks * (2048 / SECTOR_BYTES);
    const uint64_t available = first < limit ? limit - first : 0;
    if (available < count) count = (uint32_t)available;
    uint8_t buffer[SCAN_BYTES];
    uint32_t written = 0;
    int failed = 0;
    while (written < count) {
        uint32_t batch = count - written;
        if (batch > sizeof buffer / SECTOR_BYTES) batch = sizeof buffer / SECTOR_BYTES;
        const int64_t got = bebox_disk_read_at(&disk, ((uint64_t)first + written) * SECTOR_BYTES,
                                              buffer, (size_t)batch * SECTOR_BYTES);
        if (got < SECTOR_BYTES) break;
        const size_t whole_sectors = (size_t)got / SECTOR_BYTES;
        if (fwrite(buffer, SECTOR_BYTES, whole_sectors, output) != whole_sectors) {
            failed = 1;
            break;
        }
        written += (uint32_t)whole_sectors;
        if (whole_sectors < batch) break;
    }
    if (fclose(output) != 0) failed = 1;
    bebox_disk_close(&disk);
    if (failed) {
        fprintf(stderr, "cannot write %s\n", destination);
        return -1;
    }
    fprintf(report, "%u sectors written to %s\n", written, destination);
    return 0;
}

static uint32_t big32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void hexdump(FILE *out, const uint8_t *bytes, unsigned size)
{
    for (unsigned row = 0; row < size; row += 16) {
        fprintf(out, "  %04x:", row);
        for (unsigned i = 0; i < 16; ++i) fprintf(out, " %02x", bytes[row + i]);
        fputs("  ", out);
        for (unsigned i = 0; i < 16; ++i) {
            const unsigned ch = bytes[row + i];
            fputc(ch >= 32 && ch < 127 ? (int)ch : '.', out);
        }
        fputc('\n', out);
    }
}

static void apple_map(bebox_disk *disk, FILE *out)
{
    uint8_t sector[SECTOR_BYTES];
    if (bebox_disk_read_at(disk, SECTOR_BYTES, sector, sizeof sector) != sizeof sector ||
        memcmp(sector, "PM", 2) != 0) return;
    const uint32_t count = big32(sector + 4);
    fprintf(out, "cdscan: Apple partition map, %u entries\n", count);
    for (unsigned i = 1; i <= count && i < 64; ++i) {
        if (i > 1 && (bebox_disk_read_at(disk, (uint64_t)i * SECTOR_BYTES, sector,
                                         sizeof sector) != sizeof sector ||
                      memcmp(sector, "PM", 2) != 0)) break;
        fprintf(out, "  %2u: start %8u size %8u name '%.32s' type '%.32s'\n",
                i, big32(sector + 8), big32(sector + 12), (char *)sector + 16,
                (char *)sector + 48);
    }
}

static const uint8_t *find_text(const uint8_t *bytes, size_t size, const char *pattern)
{
    const size_t width = strlen(pattern);
    if (width > size) return NULL;
    for (size_t i = 0; i <= size - width; ++i)
        if (bytes[i] == (uint8_t)*pattern && memcmp(bytes + i, pattern, width) == 0) return bytes + i;
    return NULL;
}

static int boot_name(const uint8_t *bytes, size_t size)
{
    return find_text(bytes, size, "Be Boot ROM") || find_text(bytes, size, "Boot ROM version");
}

static int scan_boot_rom(bebox_disk *disk, FILE *out, uint64_t offset, unsigned number)
{
    uint8_t header[PEF_LOOKAHEAD];
    if (bebox_disk_read_at(disk, offset, header, sizeof header) != sizeof header) return 0;
    const unsigned count = (unsigned)header[0x20] << 8 | header[0x21];
    if (count == 0 || count > 16) return 0;
    uint64_t size = 0x28 + count * 28;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *section = header + 0x28 + i * 28;
        const uint64_t end = (uint64_t)big32(section + 20) + big32(section + 16);
        if (end > size) size = end;
    }
    if (size > 4u * 1024u * 1024u) return 0;
    uint8_t *container = malloc((size_t)size);
    if (!container) return 0;
    int found = 0;
    if (bebox_disk_read_at(disk, offset, container, (size_t)size) != (int64_t)size) goto done;
    found = boot_name(container, (size_t)size);
    for (unsigned i = 0; !found && i < count; ++i) {
        const uint8_t *section = container + 0x28 + i * 28;
        const uint32_t unpacked = big32(section + 12);
        if (section[24] != 2 || !unpacked || unpacked > 8u * 1024u * 1024u) continue;
        uint8_t *data = malloc(unpacked);
        if (!data) continue;
        size_t produced = 0;
        if (bebox_pef_unpack(container + big32(section + 20), big32(section + 16),
                             data, unpacked, unpacked, &produced) == PEF_UNPACK_OK)
            found = boot_name(data, produced);
        free(data);
    }
    if (found) {
        char name[64], version[18] = "";
        const uint8_t *version_text = find_text(container, (size_t)size, "ROM version");
        if (version_text) {
            size_t length = (size_t)(container + size - version_text);
            if (length > sizeof version - 1) length = sizeof version - 1;
            memcpy(version, version_text, length);
        }
        snprintf(name, sizeof name, "bootmain_cd_%u.rom", number);
        FILE *file = fopen(name, "wbx");
        if (!file) fprintf(out, "bootrom search: cannot create %s\n", name);
        else {
            const int written = fwrite(container, 1, (size_t)size, file) == size;
            const int closed = fclose(file) == 0;
            if (written && closed)
                fprintf(out, "bootrom search: Be boot ROM image at byte %llu of the CD data, "
                             "%u bytes, saved as %s (%.17s)\n",
                        (unsigned long long)offset, (unsigned)size, name, version);
            else fprintf(out, "bootrom search: cannot write %s\n", name);
        }
    }
done:
    free(container);
    return found;
}

int bebox_cdscan(const char *path, FILE *out)
{
    bebox_disk disk;
    if (bebox_disk_open_cd(&disk, path) != 0) {
        fprintf(stderr, "cannot open %s\n", path);
        return -1;
    }

    const uint64_t size = bebox_disk_logical_size(&disk);
    const uint64_t sectors = size / SECTOR_BYTES;
    report_cd(out, path, &disk);
    fprintf(out, "cdscan: %llu sectors of 512 bytes\n", (unsigned long long)sectors);
    uint8_t buffer[SCAN_BYTES + 12];
    if (bebox_disk_read_at(&disk, 0, buffer, SECTOR_BYTES) == SECTOR_BYTES) {
        fprintf(out, "cdscan: sector 0:\n");
        hexdump(out, buffer, 128);
    }
    apple_map(&disk, out);

    uint64_t scanned = 0;
    unsigned candidates = 0;
    for (uint64_t offset = 0; offset < size && candidates < 64; offset += SCAN_BYTES) {
        const int64_t got = bebox_disk_read_at(&disk, offset, buffer, SCAN_BYTES);
        if (got < SECTOR_BYTES) break;
        for (size_t i = 0; i + SECTOR_BYTES <= (size_t)got && candidates < 64; i += SECTOR_BYTES) {
            const uint8_t *sector = buffer + i;
            scanned = (offset + i) / SECTOR_BYTES + 1;
            const uint32_t marker = big32(sector);
            if ((marker == 0x20000 || marker == 0x30000) && sector[44] >= 'A' && sector[44] <= 'z' &&
                sector[45] >= 32 && sector[45] < 127) {
                fprintf(out, "cdscan: Be volume header candidate at sector %llu (%08x), name '%.32s'\n",
                        (unsigned long long)(scanned - 1), marker, (const char *)sector + 44);
                hexdump(out, sector, 64);
                ++candidates;
            }
            if (memcmp(sector + 0x20, "BFS1", 4) && memcmp(sector + 0x20, "1SFB", 4)) continue;
            const int big = memcmp(sector + 0x24, "BIGE", 4) == 0;
            const uint64_t volume = scanned - (big || scanned == 1 ? 1 : 2);
            fprintf(out, "cdscan: BFS superblock at sector %llu (%s), volume starts at sector %llu "
                         "(%llu MB into the CD), name '%.32s'\n", (unsigned long long)(scanned - 1),
                    big ? "big endian, PowerPC" : "little endian, x86", (unsigned long long)volume,
                    (unsigned long long)(volume >> 11), (const char *)sector);
            if (big) fprintf(out, "cdscan: to boot it: -cdide <image> -cdoffset %llu\n",
                             (unsigned long long)volume);
            ++candidates;
        }
    }
    fprintf(out, "cdscan: done, %llu sectors scanned\n", (unsigned long long)scanned);
    fprintf(out, "bootrom search: scanning %llu sectors for PEF containers\n", (unsigned long long)sectors);
    unsigned pefs = 0, roms = 0;
    for (uint64_t offset = 0; offset < size; offset += SCAN_BYTES) {
        const int64_t got = bebox_disk_read_at(&disk, offset, buffer, sizeof buffer);
        if (got <= 0) break;
        for (size_t i = 0; i < SCAN_BYTES && i + 12 <= (size_t)got; i += 4) {
            if (size - offset - i < PEF_LOOKAHEAD ||
                memcmp(buffer + i, "Joy!peffpwpc", 12) != 0) continue;
            ++pefs;
            if (scan_boot_rom(&disk, out, offset + i, roms)) ++roms;
        }
    }
    fprintf(out, "bootrom search: %u PEF containers, %u boot ROM images\n", pefs, roms);
    bebox_disk_close(&disk);
    return 0;
}
