/* Synthesize the partitioned FAT16 disk exposed on the IDE slave. */
#include "core/share.h"
#include "core/share_fat16.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { SECTOR = 512, PARTITION = 63, ROOT_ENTRIES = 1024, CYLINDER = 16 * 63 };

struct share_entry {
    char name[256];
    char host_name[256]; /* The host spelling or the conflict copy's path. */
    uint16_t wide[255];
    uint8_t alias[11];
    unsigned units, slots, first, clusters;
    int is_dir;
    uint64_t size;
    uint64_t content_hash;
    dev_t device;
    ino_t inode;
    share_entry *child, *next;
    int seen, rename_pending, detached;
};

void share_reset(share_vol *v)
{
    memset(v, 0, sizeof *v);
    v->cluster_bytes = SHARE_DEFAULT_MB * 32u;
    v->free_clusters = SHARE_CLUSTERS;
}

static void free_list(share_entry *entry)
{
    while (entry) {
        share_entry *next = entry->next;
        free_list(entry->child);
        free(entry);
        entry = next;
    }
}

void share_free(share_vol *v)
{
    free_list(v->root);
    v->root = NULL;
    free_list(v->baseline);
    v->baseline = NULL;
    v->baseline_ready = 0;
    free(v->img);
    v->img = NULL;
    v->img_size = 0;
    v->checkpoint_key = 0;
}

/* The on-disk name is UTF-16LE, with up to 255 code units. Reject names
 * that would collide after conversion rather than replacing characters. */
static int encode_name(share_entry *entry)
{
    const unsigned char *p = (const unsigned char *)entry->name;
    for (; *p;) {
        uint32_t cp = *p++;
        if (cp >= 0x80) {
            unsigned continuation;
            uint32_t minimum;
            if (cp >= 0xc2 && cp <= 0xdf) { cp &= 0x1f; continuation = 1; minimum = 0x80; }
            else if (cp >= 0xe0 && cp <= 0xef) { cp &= 0x0f; continuation = 2; minimum = 0x800; }
            else if (cp >= 0xf0 && cp <= 0xf4) { cp &= 7; continuation = 3; minimum = 0x10000; }
            else return -1;
            while (continuation--) {
                if ((*p & 0xc0) != 0x80) return -1;
                cp = (cp << 6) | (*p++ & 0x3f);
            }
            if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return -1;
        }
        if (cp < 32 || (cp < 128 && strchr("\"*/:<>?\\|", (int)cp))) return -1;
        if (cp > 0xffff) {
            if (entry->units >= 254) return -1;
            cp -= 0x10000;
            entry->wide[entry->units++] = (uint16_t)(0xd800 | (cp >> 10));
            cp = 0xdc00 | (cp & 0x3ff);
        }
        if (entry->units == 255) return -1;
        entry->wide[entry->units++] = (uint16_t)cp;
    }
    return entry->units && entry->wide[entry->units - 1] != ' ' &&
           entry->wide[entry->units - 1] != '.' ? 0 : -1;
}

static int short_char(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           (c && strchr("$%'_-@~`!(){}^#&", c) != NULL);
}

static int same_alias(const share_entry *list, const share_entry *entry)
{
    for (; list != entry; list = list->next)
        if (!memcmp(list->alias, entry->alias, sizeof entry->alias)) return 1;
    return 0;
}

static int assign_alias(share_entry *entry, const share_entry *list)
{
    const char *dot = strrchr(entry->name, '.');
    const size_t stem = dot ? (size_t)(dot - entry->name) : strlen(entry->name);
    const char *ext = dot ? dot + 1 : "";
    const size_t ext_len = strlen(ext);
    int exact = stem > 0 && stem <= 8 && ext_len <= 3;
    for (size_t i = 0; i < stem && exact; ++i) exact = short_char((unsigned char)entry->name[i]);
    for (size_t i = 0; i < ext_len && exact; ++i) exact = short_char((unsigned char)ext[i]);
    memset(entry->alias, ' ', sizeof entry->alias);
    if (exact) {
        memcpy(entry->alias, entry->name, stem);
        memcpy(entry->alias + 8, ext, ext_len);
        if (!same_alias(list, entry)) return 0;
    }
    uint8_t prefix[8];
    unsigned n = 0;
    for (size_t i = 0; i < stem && n < sizeof prefix; ++i) {
        unsigned char c = (unsigned char)entry->name[i];
        if (c == '.' || c == ' ') continue;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        prefix[n++] = short_char(c) ? c : '_';
    }
    if (!n) prefix[n++] = '_';
    memset(entry->alias + 8, ' ', 3);
    for (size_t i = 0, j = 8; i < ext_len && j < 11; ++i) {
        unsigned char c = (unsigned char)ext[i];
        if (c == ' ') continue;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        entry->alias[j++] = short_char(c) ? c : '_';
    }
    for (unsigned serial = 1; serial < 1000000; ++serial) {
        char suffix[8];
        const unsigned length = (unsigned)snprintf(suffix, sizeof suffix, "~%u", serial);
        const unsigned head = n < 8 - length ? n : 8 - length;
        memset(entry->alias, ' ', 8);
        memcpy(entry->alias, prefix, head);
        memcpy(entry->alias + head, suffix, length);
        if (!same_alias(list, entry)) {
            entry->slots = (entry->units + 12) / 13;
            return 0;
        }
    }
    return -1;
}

static int scan_dir(int fd, share_entry **list, unsigned depth, unsigned *remaining)
{
    if (depth > 32) { close(fd); return -1; }
    DIR *dir = fdopendir(fd);
    if (!dir) { close(fd); return -1; }
    int status = 0;
    for (;;) {
        errno = 0;
        struct dirent *item = readdir(dir);
        if (!item) { if (errno) status = -1; break; }
        if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, "..")) continue;
        struct stat info;
        if (fstatat(fd, item->d_name, &info, AT_SYMLINK_NOFOLLOW) != 0) { status = -1; break; }
        if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) continue;
        if (!*remaining || strlen(item->d_name) >= sizeof ((share_entry *)0)->name) { status = -1; break; }
        --*remaining;
        share_entry *entry = calloc(1, sizeof *entry);
        if (!entry) { status = -1; break; }
        strcpy(entry->name, item->d_name);
        entry->is_dir = S_ISDIR(info.st_mode);
        entry->size = entry->is_dir ? 0 : (uint64_t)info.st_size;
        entry->device = info.st_dev;
        entry->inode = info.st_ino;
        /* Keep cluster allocation and collision numbering deterministic. */
        share_entry **place = list;
        while (*place && ((*place)->is_dir > entry->is_dir ||
               ((*place)->is_dir == entry->is_dir && strcmp((*place)->name, entry->name) < 0)))
            place = &(*place)->next;
        entry->next = *place;
        *place = entry;
        if (encode_name(entry) != 0 || entry->size > SHARE_MAX_MB * UINT64_C(1048576)) {
            status = -1;
            break;
        }
        if (entry->is_dir) {
            int child = openat(fd, entry->name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            if (child < 0 || scan_dir(child, &entry->child, depth + 1, remaining) != 0) {
                status = -1;
                break;
            }
        }
    }
    closedir(dir);
    if (status == 0)
        for (share_entry *entry = *list; entry; entry = entry->next)
            if (assign_alias(entry, *list) != 0) return -1;
    return status;
}

static uint64_t count_clusters(share_entry *list, unsigned cluster_bytes)
{
    uint64_t used = 0;
    for (share_entry *entry = list; entry; entry = entry->next) {
        uint64_t bytes = entry->size;
        if (entry->is_dir) {
            bytes = 64;
            for (share_entry *child = entry->child; child; child = child->next)
                bytes += 32 * (1 + child->slots);
            used += count_clusters(entry->child, cluster_bytes);
        }
        entry->clusters = (unsigned)((bytes + cluster_bytes - 1) / cluster_bytes);
        used += entry->clusters;
    }
    return used;
}

int share_scan(share_vol *v, const char *dir, unsigned free_mb)
{
    share_free(v);
    share_reset(v);
    if (!dir || strlen(dir) >= sizeof v->dir) return -1;
    strcpy(v->dir, dir);
    unsigned remaining = 65524;
    const int fd = open(dir, O_RDONLY | O_DIRECTORY);
    if (fd >= 0) {
        struct stat info;
        if (fstat(fd, &info) != 0) { close(fd); return -1; }
        v->root_bound = 1;
        v->root_device = info.st_dev;
        v->root_inode = info.st_ino;
        if (scan_dir(fd, &v->root, 0, &remaining) != 0) return -1;
    }
    v->is_empty = v->root == NULL;
    v->top_entries = 1;
    for (share_entry *entry = v->root; entry; entry = entry->next)
        v->top_entries += 1 + entry->slots;
    if (v->top_entries > ROOT_ENTRIES) { v->too_many = 1; return -1; }

    const uint64_t free_bytes = (free_mb ? free_mb : SHARE_DEFAULT_MB) * UINT64_C(1048576);
    for (unsigned size = SECTOR; size <= 32768; size *= 2) {
        const uint64_t used = count_clusters(v->root, size);
        uint64_t total = free_bytes / size + used;
        if (total < 4085) total = 4085;
        if (total >= 65525) continue;
        v->cluster_bytes = size;
        v->free_clusters = (uint32_t)(total - used);
        v->used_clusters = (uint32_t)used;
        return 0;
    }
    v->too_large = 1;
    return -1;
}

static void le16(uint8_t *p, unsigned value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void le32(uint8_t *p, uint32_t value)
{
    le16(p, value);
    le16(p + 2, value >> 16);
}

static void fat_directory_entry(uint8_t *dest, const uint8_t *name, unsigned attr,
                                unsigned cluster, uint32_t length)
{
    memcpy(dest, name, 11);
    dest[11] = (uint8_t)attr;
    if (attr != 8) {
        le16(dest + 16, 0x21); /* 1980-01-01 for synthesized entries */
        le16(dest + 18, 0x21);
        le16(dest + 24, 0x21);
    }
    le16(dest + 26, cluster);
    le32(dest + 28, length);
}

static uint8_t *write_entries(uint8_t *dest, const share_entry *list)
{
    static const uint8_t offsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    for (const share_entry *entry = list; entry; entry = entry->next) {
        unsigned sum = 0;
        for (unsigned i = 0; i < 11; ++i)
            sum = (((sum >> 1) | (sum << 7)) + entry->alias[i]) & 255;
        for (unsigned slot = entry->slots; slot; --slot, dest += 32) {
            dest[0] = (uint8_t)(slot | (slot == entry->slots ? 0x40 : 0));
            dest[11] = 0x0f;
            dest[13] = (uint8_t)sum;
            for (unsigned i = 0; i < 13; ++i) {
                const unsigned index = (slot - 1) * 13 + i;
                const unsigned value = index < entry->units ? entry->wide[index] :
                                       index == entry->units ? 0 : 0xffff;
                le16(dest + offsets[i], value);
            }
        }
        fat_directory_entry(dest, entry->alias, entry->is_dir ? 0x10 : 0x20,
                            entry->first, (uint32_t)entry->size);
        dest += 32;
    }
    return dest;
}

static void allocate_clusters(share_entry *list, uint8_t *fat, unsigned *next)
{
    for (share_entry *entry = list; entry; entry = entry->next) {
        entry->first = entry->clusters ? *next : 0;
        for (unsigned i = 0; i < entry->clusters; ++i, ++*next)
            le16(fat + *next * 2, i + 1 == entry->clusters ? 0xffff : *next + 1);
    }
    for (share_entry *entry = list; entry; entry = entry->next)
        if (entry->is_dir) allocate_clusters(entry->child, fat, next);
}

static const uint64_t hash_start = UINT64_C(14695981039346656037);

static uint64_t hash_bytes(uint64_t hash, const uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * UINT64_C(1099511628211);
    return hash;
}

static int copy_file(int dir, share_entry *entry, uint8_t *dest)
{
    int fd = openat(dir, entry->name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    struct stat info;
    int ok = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && (uint64_t)info.st_size == entry->size;
    for (size_t copied = 0; ok && copied < entry->size;) {
        ssize_t n = read(fd, dest + copied, (size_t)entry->size - copied);
        if (n > 0) copied += (size_t)n;
        else if (n == 0 || errno != EINTR) ok = 0;
    }
    if (ok) entry->content_hash = hash_bytes(hash_start, dest, (size_t)entry->size);
    close(fd);
    return ok ? 0 : -1;
}

static int write_data(int fd, share_entry *list, unsigned parent,
                      uint8_t *data, unsigned cluster_bytes)
{
    for (share_entry *entry = list; entry; entry = entry->next) {
        uint8_t *dest = entry->first ? data + (size_t)(entry->first - 2) * cluster_bytes : NULL;
        if (entry->is_dir) {
            int child = openat(fd, entry->name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            if (child < 0) return -1;
            fat_directory_entry(dest, (const uint8_t *)".          ", 0x10, entry->first, 0);
            fat_directory_entry(dest + 32, (const uint8_t *)"..         ", 0x10, parent, 0);
            write_entries(dest + 64, entry->child);
            const int result = write_data(child, entry->child, entry->first, data, cluster_bytes);
            close(child);
            if (result != 0) return -1;
        } else if (copy_file(fd, entry, dest) != 0) return -1;
    }
    return 0;
}

int share_build(share_vol *v)
{
    if (v->too_many || v->too_large) return -1;
    free_list(v->baseline);
    v->baseline = NULL;
    v->baseline_ready = 0;
    const unsigned clusters = v->free_clusters + v->used_clusters;
    const unsigned fat_sectors = (2 * (clusters + 2) + SECTOR - 1) / SECTOR;
    const unsigned data_sector = 1 + 2 * fat_sectors + ROOT_ENTRIES / 16;
    const unsigned spc = v->cluster_bytes / SECTOR;
    const unsigned sectors = data_sector + clusters * spc;
    const unsigned padded = (PARTITION + sectors + CYLINDER - 1) / CYLINDER * CYLINDER;
    free(v->img);
    v->img_size = 0;
    v->checkpoint_key = 0;
    v->img = calloc(padded, SECTOR);
    if (!v->img) return -1;
    uint8_t *mbr = v->img;
    uint8_t *partition = mbr + 446;
    partition[1] = partition[5] = 0xfe;
    partition[2] = partition[3] = partition[6] = partition[7] = 0xff;
    partition[4] = sectors < 65536 ? 4 : 6;
    le32(partition + 8, PARTITION);
    le32(partition + 12, sectors);
    le16(mbr + 510, 0xaa55);

    uint8_t *boot = mbr + PARTITION * SECTOR;
    memcpy(boot, "\xeb\x3c\x90MSWIN4.1", 11);
    le16(boot + 11, SECTOR);
    boot[13] = (uint8_t)spc;
    le16(boot + 14, 1);
    boot[16] = 2;
    le16(boot + 17, ROOT_ENTRIES);
    if (sectors < 65536) le16(boot + 19, sectors);
    else le32(boot + 32, sectors);
    boot[21] = 0xf8;
    le16(boot + 22, fat_sectors);
    le16(boot + 24, 63);
    le16(boot + 26, 255);
    le32(boot + 28, PARTITION);
    boot[36] = 0x80;
    boot[38] = 0x29;
    memcpy(boot + 43, "BEBOXSHARE FAT16   ", 19);
    le16(boot + 510, 0xaa55);

    uint8_t *fat = boot + SECTOR;
    le16(fat, 0xfff8);
    le16(fat + 2, 0xffff);
    unsigned next = 2;
    allocate_clusters(v->root, fat, &next);
    const size_t fat_bytes = (size_t)fat_sectors * SECTOR;
    memcpy(fat + fat_bytes, fat, fat_bytes);
    uint8_t *root = fat + 2 * fat_bytes;
    fat_directory_entry(root, (const uint8_t *)"BEBOXSHARE ", 8, 0, 0);
    write_entries(root + 32, v->root);
    if (v->root) {
        int fd = open(v->dir, O_RDONLY | O_DIRECTORY);
        struct stat info;
        const int matches = fd >= 0 && v->root_bound && fstat(fd, &info) == 0 &&
                            info.st_dev == v->root_device && info.st_ino == v->root_inode;
        const int result = matches ? write_data(fd, v->root, 0, boot + (size_t)data_sector * SECTOR,
                                               v->cluster_bytes) : -1;
        if (fd >= 0) close(fd);
        if (result != 0) { free(v->img); v->img = NULL; return -1; }
    }
    if (!*v->img_name) strcpy(v->img_name, "bebox_share.img");
    v->img_size = (size_t)padded * SECTOR;
    if (v->root_bound) {
        /* The synthesized image is deterministic. Hash the written region and
         * bind it to the original directory without reading the empty tail. */
        const size_t used = (size_t)(PARTITION + data_sector) * SECTOR +
                            (size_t)v->used_clusters * v->cluster_bytes;
        uint8_t identity[16];
        const uint64_t device = (uint64_t)v->root_device, inode = (uint64_t)v->root_inode;
        for (unsigned i = 0; i < 8; ++i) {
            identity[i] = (uint8_t)(device >> (8 * i));
            identity[8 + i] = (uint8_t)(inode >> (8 * i));
        }
        const uint64_t key = hash_bytes(hash_bytes(hash_start, identity, sizeof identity),
                                        v->img, used);
        v->checkpoint_key = key ? key : 1;
    }
    return 0;
}

void share_print_summary(const share_vol *v, FILE *out)
{
    const unsigned clusters = v->free_clusters + v->used_clusters;
    fprintf(out, "share: %s -> %s, FAT16, %u clusters of %u bytes (%u used), %zu MB\n",
            v->dir, v->img_name, clusters, v->cluster_bytes, v->used_clusters,
            v->img_size / 1048576);
}

typedef struct {
    unsigned written, conflicts, renamed, deleted, directories_created, directories_removed;
} share_changes;

static int init_baseline(share_entry **dest, const share_entry *source)
{
    for (; source; source = source->next) {
        share_entry *entry = calloc(1, sizeof *entry);
        if (!entry) return -1;
        *dest = entry;
        strcpy(entry->name, source->name);
        strcpy(entry->host_name, source->name);
        entry->is_dir = source->is_dir;
        entry->size = source->size;
        entry->content_hash = source->content_hash;
        entry->device = source->device;
        entry->inode = source->inode;
        if (init_baseline(&entry->child, source->child) != 0) return -1;
        dest = &entry->next;
    }
    return 0;
}

static share_entry *original_entry(share_entry *list, const char *name)
{
    for (; list; list = list->next)
        if (!strcmp(list->name, name)) return list;
    return NULL;
}

static int guest_has_entry(const share_fat_entry *list, const char *name)
{
    for (; list; list = list->next)
        if (!strcmp(list->name, name)) return 1;
    return 0;
}

static int write_all(int fd, const uint8_t *bytes, size_t count)
{
    while (count) {
        const ssize_t written = write(fd, bytes, count);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return -1;
        bytes += written;
        count -= (size_t)written;
    }
    return 0;
}

static int guest_file(const share_fat16 *volume, const share_fat_entry *file,
                      int fd, uint64_t *digest)
{
    uint32_t remaining = file->size;
    uint64_t hash = hash_start;
    for (unsigned i = 0; remaining && i < file->cluster_count; ++i) {
        const uint8_t *data = share_fat16_cluster(volume, file->clusters[i]);
        const size_t count = remaining < volume->cluster_bytes ? remaining : volume->cluster_bytes;
        if (!data || (fd >= 0 && write_all(fd, data, count) != 0)) return -1;
        if (digest) hash = hash_bytes(hash, data, count);
        remaining -= (uint32_t)count;
    }
    if (digest) *digest = hash;
    return remaining ? -1 : 0;
}

static int host_file_matches(int dir, const share_entry *original, mode_t *permissions)
{
    const int fd = openat(dir, original->host_name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    struct stat info;
    int same = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
               info.st_dev == original->device && info.st_ino == original->inode &&
               (uint64_t)info.st_size == original->size;
    uint64_t hash = hash_start;
    uint64_t remaining = original->size;
    uint8_t buffer[8192];
    while (same && remaining) {
        const size_t count = remaining < sizeof buffer ? (size_t)remaining : sizeof buffer;
        const ssize_t got = read(fd, buffer, count);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) { same = 0; break; }
        hash = hash_bytes(hash, buffer, (size_t)got);
        remaining -= (size_t)got;
    }
    if (same) {
        struct stat after;
        same = fstatat(dir, original->host_name, &after, AT_SYMLINK_NOFOLLOW) == 0 &&
               after.st_dev == info.st_dev && after.st_ino == info.st_ino &&
               after.st_size == info.st_size && after.st_mtime == info.st_mtime &&
               hash == original->content_hash;
        if (same && permissions) *permissions = info.st_mode & 0777;
    }
    close(fd);
    return same;
}

static int existing_subdirectory(int dir, const share_entry *original)
{
    if (!original || !original->is_dir) return -1;
    const int fd = openat(dir, original->host_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) return -1;
    struct stat info;
    if (fstat(fd, &info) == 0 && info.st_dev == original->device && info.st_ino == original->inode)
        return fd;
    close(fd);
    return -1;
}

static void conflict_name(char output[256], const char *name, unsigned index)
{
    char suffix[24];
    if (index == 1) snprintf(suffix, sizeof suffix, ".from-beos");
    else snprintf(suffix, sizeof suffix, ".from-beos.%u", index);
    size_t prefix = strlen(name);
    const size_t capacity = 255 - strlen(suffix);
    if (prefix > capacity) {
        prefix = capacity;
        while (prefix && ((unsigned char)name[prefix] & 0xc0) == 0x80) --prefix;
    }
    snprintf(output, 256, "%.*s%s", (int)prefix, name, suffix);
}

static int host_entry_matches(int dir, const share_entry *entry, const char *name)
{
    struct stat info;
    return fstatat(dir, name, &info, AT_SYMLINK_NOFOLLOW) == 0 &&
           info.st_dev == entry->device && info.st_ino == entry->inode &&
           (entry->is_dir ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode));
}

static int has_exact_name(int dir, const char *name)
{
    int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY);
    if (fd < 0) return -1;
    DIR *stream = fdopendir(fd);
    if (!stream) { close(fd); return -1; }
    int result = 0;
    for (;;) {
        errno = 0;
        struct dirent *item = readdir(stream);
        if (!item) { if (errno) result = -1; break; }
        if (!strcmp(item->d_name, name)) { result = 1; break; }
    }
    closedir(stream);
    return result;
}

static share_entry *case_alias(int dir, share_entry *original, const share_fat_entry *guest,
                               const share_fat_entry *entry)
{
    struct stat target;
    if (fstatat(dir, entry->name, &target, AT_SYMLINK_NOFOLLOW) != 0 ||
        has_exact_name(dir, entry->name) != 0) return NULL;
    for (; original; original = original->next) {
        if (original->seen || original->is_dir != entry->is_dir ||
            original->device != target.st_dev || original->inode != target.st_ino ||
            guest_has_entry(guest, original->name) ||
            !host_entry_matches(dir, original, original->host_name) ||
            has_exact_name(dir, original->host_name) != 1) continue;
        return original;
    }
    return NULL;
}

static int commit_guest_file(const share_fat16 *volume, int dir, const share_fat_entry *file,
                             share_entry *original, int is_new, int change_case, share_changes *changes)
{
    uint64_t digest;
    if (guest_file(volume, file, -1, &digest) != 0) return -1;
    mode_t permissions;
    const int same_guest_file = !is_new && !original->is_dir && original->size == file->size &&
                                original->content_hash == digest;
    if (same_guest_file && !change_case) {
        original->rename_pending = 0;
        return 0;
    }
    const int replace = !is_new && !original->is_dir && host_file_matches(dir, original, &permissions);
    if (same_guest_file && replace) {
        original->rename_pending = change_case;
        return 0;
    }

    static unsigned serial;
    char temp[64];
    int fd;
    do {
        snprintf(temp, sizeof temp, ".bebox-share-%ld-%u", (long)getpid(), ++serial);
        fd = openat(dir, temp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0666);
    } while (fd < 0 && errno == EEXIST);
    if (fd < 0) return -1;
    struct stat info;
    int ok = guest_file(volume, file, fd, NULL) == 0 &&
             (!replace || fchmod(fd, permissions) == 0) &&
             fsync(fd) == 0 && fstat(fd, &info) == 0;
    if (close(fd) != 0) ok = 0;
    char published[256];
    if (ok) {
        if (replace && host_file_matches(dir, original, NULL)) {
            strcpy(published, original->host_name);
            ok = renameat(dir, temp, dir, published) == 0;
        } else {
            change_case = 0;
            strcpy(published, file->name);
            ok = is_new && linkat(dir, temp, dir, published, 0) == 0;
            if (!ok && (!is_new || errno == EEXIST)) {
                for (unsigned i = 1; i <= 1000; ++i) {
                    conflict_name(published, file->name, i);
                    if (linkat(dir, temp, dir, published, 0) == 0) {
                        ++changes->conflicts;
                        ok = 1;
                        break;
                    }
                    if (errno != EEXIST) break;
                }
            }
        }
    }
    unlinkat(dir, temp, 0);
    if (!ok) return -1;

    free_list(original->child);
    original->child = NULL;
    original->is_dir = 0;
    original->device = info.st_dev;
    original->inode = info.st_ino;
    original->size = file->size;
    original->content_hash = digest;
    original->rename_pending = change_case;
    strcpy(original->host_name, published);
    ++changes->written;
    return 0;
}

static int guest_tree_matches(const share_fat16 *volume, share_entry *original,
                              const share_fat_entry *guest)
{
    for (const share_fat_entry *entry = guest; entry; entry = entry->next) {
        const share_entry *before = original_entry(original, entry->name);
        if (!before || before->is_dir != entry->is_dir || before->size != entry->size) return 0;
        if (entry->is_dir) {
            if (!guest_tree_matches(volume, before->child, entry->child)) return 0;
        } else {
            uint64_t digest;
            if (guest_file(volume, entry, -1, &digest) != 0 || before->content_hash != digest) return 0;
        }
    }
    for (const share_entry *before = original; before; before = before->next)
        if (!guest_has_entry(guest, before->name)) return 0;
    return 1;
}

static int create_guest_directory(int dir, const share_fat_entry *guest, share_entry *entry,
                                  int is_new, share_changes *changes)
{
    char name[256];
    strcpy(name, guest->name);
    for (unsigned i = is_new ? 0 : 1; i <= 1000; ++i) {
        if (i) conflict_name(name, guest->name, i);
        if (mkdirat(dir, name, 0777) != 0) {
            if (errno == EEXIST) continue;
            return -1;
        }
        struct stat info;
        if (fstatat(dir, name, &info, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISDIR(info.st_mode)) return -1;
        free_list(entry->child);
        entry->child = NULL;
        entry->is_dir = 1;
        entry->size = 0;
        entry->device = info.st_dev;
        entry->inode = info.st_ino;
        entry->rename_pending = 0;
        strcpy(entry->host_name, name);
        ++changes->directories_created;
        if (i) ++changes->conflicts;
        return 0;
    }
    return -1;
}

static void clear_merge_marks(share_entry *original)
{
    for (; original; original = original->next) {
        original->seen = 0;
        original->detached = 0;
        clear_merge_marks(original->child);
    }
}

static int write_guest_tree(const share_fat16 *volume, int dir, share_entry **original,
                            const share_fat_entry *guest, share_changes *changes)
{
    for (const share_fat_entry *entry = guest; entry; entry = entry->next) {
        share_entry *before = original_entry(*original, entry->name);
        if (!before) before = case_alias(dir, *original, guest, entry);
        const int is_new = before == NULL;
        const int change_case = !is_new && strcmp(before->host_name, entry->name) != 0 &&
                                (before->rename_pending || strcmp(before->name, entry->name) != 0);
        if (is_new) {
            before = calloc(1, sizeof *before);
            if (!before) return -1;
        }

        if (!entry->is_dir) {
            if (commit_guest_file(volume, dir, entry, before, is_new, change_case, changes) != 0) {
                if (is_new) free(before);
                return -1;
            }
        } else if (!before->is_dir || !host_entry_matches(dir, before, before->host_name)) {
            if (before->is_dir && !change_case &&
                guest_tree_matches(volume, before->child, entry->child)) {
                before->detached = 1;
            } else if (create_guest_directory(dir, entry, before, is_new, changes) != 0) {
                if (is_new) free(before);
                return -1;
            }
        } else {
            before->rename_pending = change_case;
        }

        strcpy(before->name, entry->name);
        if (is_new) {
            before->next = *original;
            *original = before;
        }
        before->seen = 1;
        if (entry->is_dir && !before->detached) {
            const int child = existing_subdirectory(dir, before);
            if (child < 0) return -1;
            const int result = write_guest_tree(volume, child, &before->child, entry->child, changes);
            close(child);
            if (result != 0) return -1;
        }
    }
    return 0;
}

static int rename_guest_entries(int dir, share_entry *original, share_changes *changes)
{
    for (; original; original = original->next) {
        if (!original->seen || original->detached) continue;
        if (original->rename_pending) {
            if (!host_entry_matches(dir, original, original->host_name) ||
                !host_entry_matches(dir, original, original->name) ||
                (!original->is_dir && !host_file_matches(dir, original, NULL))) return -1;
            const int source = has_exact_name(dir, original->host_name);
            const int target = has_exact_name(dir, original->name);
            if (source == 1 && target == 0) {
                if (renameat(dir, original->host_name, dir, original->name) != 0 ||
                    has_exact_name(dir, original->name) != 1) return -1;
                ++changes->renamed;
            } else if (source != 0 || target != 1) {
                /* Two exact spellings may be distinct hard links. */
                return -1;
            }
            strcpy(original->host_name, original->name);
            original->rename_pending = 0;
        }
        if (original->is_dir) {
            const int child = existing_subdirectory(dir, original);
            if (child < 0) return -1;
            const int result = rename_guest_entries(child, original->child, changes);
            close(child);
            if (result != 0) return -1;
        }
    }
    return 0;
}

static int delete_guest_entries(int dir, share_entry **original, share_changes *changes)
{
    while (*original) {
        share_entry *entry = *original;
        if (entry->is_dir && !entry->detached &&
            host_entry_matches(dir, entry, entry->host_name)) {
            const int child = existing_subdirectory(dir, entry);
            if (child < 0) return -1;
            if (!entry->seen) clear_merge_marks(entry->child);
            const int result = delete_guest_entries(child, &entry->child, changes);
            close(child);
            if (result != 0) return -1;
            if (!entry->seen && host_entry_matches(dir, entry, entry->host_name)) {
                if (unlinkat(dir, entry->host_name, AT_REMOVEDIR) == 0) {
                    ++changes->directories_removed;
                } else if (errno != ENOENT && errno != ENOTEMPTY && errno != EEXIST) {
                    return -1;
                }
            }
        } else if (!entry->is_dir && !entry->seen && host_file_matches(dir, entry, NULL)) {
            if (unlinkat(dir, entry->host_name, 0) == 0) ++changes->deleted;
            else if (errno != ENOENT) return -1;
        }

        if (!entry->seen) {
            *original = entry->next;
            entry->next = NULL;
            free_list(entry);
        } else {
            original = &entry->next;
        }
    }
    return 0;
}

int share_writeback(share_vol *v, FILE *out)
{
    share_fat16 volume;
    if (share_fat16_parse(&volume, v->img, v->img_size) != 0) {
        fprintf(out, "share: invalid FAT16 image, nothing synced\n");
        return -1;
    }
    if (volume.cluster_bytes != v->cluster_bytes || volume.clusters != v->free_clusters + v->used_clusters) {
        share_fat16_free(&volume);
        fprintf(out, "share: FAT16 geometry changed, nothing synced\n");
        return -1;
    }
    const int dir = open(v->dir, O_RDONLY | O_DIRECTORY);
    struct stat info;
    if (dir < 0 || !v->root_bound || fstat(dir, &info) != 0 ||
        info.st_dev != v->root_device || info.st_ino != v->root_inode) {
        if (dir >= 0) close(dir);
        share_fat16_free(&volume);
        fprintf(out, "share: cannot reopen original directory %s\n", v->dir);
        return -1;
    }
    share_changes changes = {0};
    if (!v->baseline_ready && init_baseline(&v->baseline, v->root) == 0) {
        v->baseline_ready = 1;
    }
    int result = -1;
    if (v->baseline_ready) {
        clear_merge_marks(v->baseline);
        result = write_guest_tree(&volume, dir, &v->baseline, volume.root, &changes);
        if (result == 0) result = rename_guest_entries(dir, v->baseline, &changes);
        if (result == 0) result = delete_guest_entries(dir, &v->baseline, &changes);
    } else {
        free_list(v->baseline);
        v->baseline = NULL;
    }
    close(dir);
    share_fat16_free(&volume);
    fprintf(out, "share: back to %s: %u files written, %u conflicts, %u renamed, %u deleted, "
                 "%u directories created, %u removed\n", v->dir, changes.written, changes.conflicts,
            changes.renamed, changes.deleted, changes.directories_created, changes.directories_removed);
    return result;
}
