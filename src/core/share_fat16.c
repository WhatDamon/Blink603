/* Read the guest's FAT16 directory tree without accessing the host filesystem. */
#include "share_fat16.h"

#include <stdlib.h>
#include <string.h>

enum {
    SECTOR = 512,
    DIR_SLOT = 32,
    ATTR_LABEL = 0x08,
    ATTR_DIR = 0x10,
    ATTR_ARCHIVE = 0x20,
    ATTR_LFN = 0x0f,
    FAT_RESERVED = 0xfff0,
    FAT_EOC = 0xfff8,
    MAX_DEPTH = 32,
    MAX_ENTRIES = 65524,
    LFN_MAX_UNITS = 255,
    LFN_SLOT_UNITS = 13,
    LFN_MAX_SLOTS = 20
};

struct reader {
    share_fat16 *vol;
    const uint8_t *fat, *mirror;
    uint8_t *claimed;
    uint16_t *chain;
    unsigned entries;
};

struct lfn {
    uint16_t units[LFN_MAX_SLOTS * LFN_SLOT_UNITS];
    unsigned slots, remaining, checksum;
};

static unsigned le16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | (uint32_t)le16(p + 2) << 16;
}

static void free_entries(share_fat_entry *entry)
{
    while (entry) {
        share_fat_entry *next = entry->next;
        free_entries(entry->child);
        free(entry->clusters);
        free(entry);
        entry = next;
    }
}

void share_fat16_free(share_fat16 *vol)
{
    if (!vol) return;
    free_entries(vol->root);
    *vol = (share_fat16){0};
}

const uint8_t *share_fat16_cluster(const share_fat16 *vol, unsigned cluster)
{
    if (!vol || !vol->data || cluster < 2 || cluster >= FAT_RESERVED ||
        cluster - 2 >= vol->clusters) return NULL;
    return vol->data + (size_t)(cluster - 2) * vol->cluster_bytes;
}

static int load_chain(struct reader *r, share_fat_entry *entry, unsigned cluster)
{
    const unsigned bytes = r->vol->cluster_bytes;
    const unsigned needed = entry->size / bytes + (entry->size % bytes != 0);
    if (!entry->is_dir && !needed) return cluster == 0 ? 0 : -1;
    if (needed > r->vol->clusters) return -1;

    unsigned count = 0;
    for (;;) {
        /* A single ownership map covers every reachable directory and file. */
        if (!share_fat16_cluster(r->vol, cluster) || r->claimed[cluster]) return -1;
        r->claimed[cluster] = 1;
        r->chain[count++] = (uint16_t)cluster;
        const unsigned next = le16(r->fat + cluster * 2);
        if (r->mirror && next != le16(r->mirror + cluster * 2)) return -1;
        if (next >= FAT_EOC) break;
        if (!entry->is_dir && count >= needed) return -1;
        cluster = next;
    }
    if (!entry->is_dir && count != needed) return -1;
    entry->clusters = malloc(count * sizeof *entry->clusters);
    if (!entry->clusters) return -1;
    memcpy(entry->clusters, r->chain, count * sizeof *entry->clusters);
    entry->cluster_count = count;
    return 0;
}

static int lfn_slot(struct lfn *lfn, const uint8_t *slot)
{
    static const uint8_t offsets[] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    const unsigned ordinal = slot[0] & 0x1f;
    if (!ordinal || ordinal > LFN_MAX_SLOTS || (slot[0] & 0xa0) ||
        slot[12] || le16(slot + 26)) return -1;
    if (slot[0] & 0x40) {
        if (lfn->slots) return -1;
        lfn->slots = lfn->remaining = ordinal;
        lfn->checksum = slot[13];
    }
    if (ordinal != lfn->remaining || slot[13] != lfn->checksum) return -1;
    --lfn->remaining;
    for (unsigned i = 0; i < LFN_SLOT_UNITS; ++i)
        lfn->units[(ordinal - 1) * LFN_SLOT_UNITS + i] = (uint16_t)le16(slot + offsets[i]);
    return 0;
}

static int utf8_append(char name[256], unsigned *length, uint32_t cp)
{
    if (cp < 32 || (cp < 128 && strchr("\"*/:<>?\\|", (int)cp))) return -1;
    const unsigned width = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (*length + width >= 256) return -1;
    char *out = name + *length;
    *length += width;
    for (unsigned i = width - 1; i > 0; --i) {
        out[i] = (char)(0x80 | (cp & 0x3f));
        cp >>= 6;
    }
    static const uint8_t prefix[] = {0, 0, 0xc0, 0xe0, 0xf0};
    out[0] = (char)(prefix[width] | cp);
    return 0;
}

static int long_name(const struct lfn *lfn, const uint8_t *alias, char name[256])
{
    unsigned sum = 0;
    for (unsigned i = 0; i < 11; ++i)
        sum = (((sum >> 1) | (sum << 7)) + alias[i]) & 0xff;
    if (lfn->remaining || sum != lfn->checksum) return -1;

    const unsigned capacity = lfn->slots * LFN_SLOT_UNITS;
    unsigned units = 0;
    while (units < capacity && lfn->units[units] != 0) ++units;
    /* At a multiple of 13, BeOS writes an extra slot for the terminator. */
    if (!units || units < capacity - LFN_SLOT_UNITS || units > LFN_MAX_UNITS) return -1;
    for (unsigned i = units + 1; i < capacity; ++i)
        if (lfn->units[i] != 0xffff) return -1;

    unsigned length = 0;
    for (unsigned i = 0; i < units; ++i) {
        uint32_t cp = lfn->units[i];
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (++i == units || lfn->units[i] < 0xdc00 || lfn->units[i] > 0xdfff)
                return -1;
            cp = 0x10000 + ((cp - 0xd800) << 10) + (lfn->units[i] - 0xdc00);
        } else if ((cp >= 0xdc00 && cp <= 0xdfff) || cp == 0xffff) {
            return -1;
        }
        if (utf8_append(name, &length, cp) != 0) return -1;
    }
    if (name[length - 1] == '.' || name[length - 1] == ' ') return -1;
    name[length] = '\0';
    return 0;
}

/* FAT16 has no code-page field. Use the original DOS OEM code page for SFNs. */
static const uint16_t cp437[] = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7,
    0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
    0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9,
    0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192,
    0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba,
    0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
    0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f,
    0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b,
    0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
    0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4,
    0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229,
    0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248,
    0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0
};

static uint32_t lower_short(uint32_t cp)
{
    if ((cp >= 'A' && cp <= 'Z') || (cp >= 0x00c0 && cp <= 0x00de)) return cp + 0x20;
    if (cp >= 0x0391 && cp <= 0x03a9) return cp + 0x20;
    return cp;
}

static int short_name(const uint8_t *slot, char name[256])
{
    unsigned length = 0;
    for (unsigned part = 0; part < 2; ++part) {
        const unsigned start = part ? 8 : 0;
        unsigned end = part ? 11 : 8;
        while (end > start && slot[end - 1] == ' ') --end;
        if (start == end) {
            if (!part) return -1;
            break;
        }
        if (part) name[length++] = '.';
        for (unsigned i = start; i < end; ++i) {
            const unsigned raw = i == 0 && slot[i] == 0x05 ? 0xe5 : slot[i];
            if (raw <= ' ' || raw == 0x7f || (raw < 128 && strchr(".+,;=[]", (int)raw)))
                return -1;
            uint32_t cp = raw < 128 ? raw : cp437[raw - 128];
            if (slot[12] & (part ? 0x10 : 0x08)) cp = lower_short(cp);
            if (utf8_append(name, &length, cp) != 0) return -1;
        }
    }
    name[length] = '\0';
    return 0;
}

static int directory_marker(const uint8_t *slot, unsigned position, unsigned cluster)
{
    const char *name = position == 0 ? ".          " : "..         ";
    /* BeOS sets the archive bit on the two directory links it creates. */
    return memcmp(slot, name, 11) == 0 && (slot[11] & ~ATTR_ARCHIVE) == ATTR_DIR &&
           le16(slot + 20) == 0 && le16(slot + 26) == cluster && le32(slot + 28) == 0;
}

static int compare_entries(const void *a, const void *b)
{
    const share_fat_entry *const *first = a;
    const share_fat_entry *const *second = b;
    return strcmp((*first)->name, (*second)->name);
}

static int unique_names(const share_fat_entry *list, unsigned count)
{
    if (count < 2) return 0;
    const share_fat_entry **sorted = malloc(count * sizeof *sorted);
    if (!sorted) return -1;
    for (unsigned i = 0; i < count; ++i, list = list->next) sorted[i] = list;
    qsort(sorted, count, sizeof *sorted, compare_entries);
    int status = 0;
    for (unsigned i = 1; i < count; ++i) {
        if (!strcmp(sorted[i - 1]->name, sorted[i]->name)) {
            status = -1;
            break;
        }
    }
    free(sorted);
    return status;
}

static int read_directory(struct reader *r, const uint8_t *root, unsigned root_slots,
                          const share_fat_entry *dir, unsigned parent, unsigned depth,
                          share_fat_entry **list)
{
    if (depth > MAX_DEPTH) return -1;
    struct lfn lfn = {0};
    share_fat_entry **tail = list;
    unsigned count = 0;
    const unsigned blocks = dir ? dir->cluster_count : 1;
    const unsigned slots = dir ? r->vol->cluster_bytes / DIR_SLOT : root_slots;

    for (unsigned block = 0; block < blocks; ++block) {
        const uint8_t *slot = dir ? share_fat16_cluster(r->vol, dir->clusters[block]) : root;
        for (unsigned i = 0; i < slots; ++i, slot += DIR_SLOT) {
            if (dir && block == 0 && i < 2) {
                if (!directory_marker(slot, i, i == 0 ? dir->clusters[0] : parent)) return -1;
                continue;
            }
            if (slot[0] == 0) goto end;
            if (slot[0] == 0xe5) {
                if (lfn.slots) return -1;
                continue;
            }
            const unsigned attr = slot[11];
            if (attr == ATTR_LFN) {
                if (lfn_slot(&lfn, slot) != 0) return -1;
                continue;
            }
            const unsigned cluster = le16(slot + 26);
            const uint32_t size = le32(slot + 28);
            if ((attr & 0xc0) || le16(slot + 20)) return -1;
            if (attr & ATTR_LABEL) {
                if (dir || attr != ATTR_LABEL || lfn.slots || cluster || size) return -1;
                continue;
            }

            char name[sizeof ((share_fat_entry *)0)->name];
            if (short_name(slot, name) != 0) return -1;
            if (lfn.slots && long_name(&lfn, slot, name) != 0) return -1;
            lfn.slots = 0;
            const int is_dir = (attr & ATTR_DIR) != 0;
            if ((is_dir && size) || r->entries == MAX_ENTRIES) return -1;
            share_fat_entry *entry = calloc(1, sizeof *entry);
            if (!entry) return -1;
            *tail = entry;
            tail = &entry->next;
            ++r->entries;
            ++count;
            strcpy(entry->name, name);
            entry->size = size;
            entry->is_dir = is_dir;
            if (load_chain(r, entry, cluster) != 0) return -1;
            if (is_dir && read_directory(r, NULL, 0, entry, dir ? dir->clusters[0] : 0,
                                         depth + 1, &entry->child) != 0) return -1;
        }
    }
end:
    if (lfn.slots) return -1;
    return unique_names(*list, count);
}

int share_fat16_parse(share_fat16 *vol, const uint8_t *image, size_t length)
{
    if (!vol) return -1;
    *vol = (share_fat16){0};
    if (!image || length < SECTOR || le16(image + 510) != 0xaa55) return -1;

    const uint8_t *part = image + 446;
    for (; part < image + 510; part += 16)
        if (part[4] == 0x04 || part[4] == 0x06 || part[4] == 0x0e) break;
    if (part == image + 510 || (part[0] != 0 && part[0] != 0x80)) return -1;

    const uint32_t start = le32(part + 8), extent = le32(part + 12);
    const size_t image_sectors = length / SECTOR;
    if (!start || !extent || start >= image_sectors || extent > image_sectors - start)
        return -1;
    const uint8_t *boot = image + (size_t)start * SECTOR;
    if (le16(boot + 510) != 0xaa55 || le16(boot + 11) != SECTOR) return -1;

    const unsigned spc = boot[13], reserved = le16(boot + 14), fats = boot[16];
    const unsigned root_slots = le16(boot + 17), fat_sectors = le16(boot + 22);
    const uint32_t total16 = le16(boot + 19), total32 = le32(boot + 32);
    const uint32_t total = total16 ? total16 : total32;
    if (!spc || spc > 64 || (spc & (spc - 1)) || !reserved || (fats != 1 && fats != 2) ||
        !root_slots || !fat_sectors || (total16 && total32) || total > extent) return -1;

    const unsigned root_sectors = (root_slots * DIR_SLOT + SECTOR - 1) / SECTOR;
    const unsigned root_start = reserved + fats * fat_sectors;
    const unsigned data_start = root_start + root_sectors;
    if (data_start >= total) return -1;
    const uint32_t clusters = (total - data_start) / spc;
    if (clusters < 4085 || clusters > 65524 || clusters + 2 > fat_sectors * (SECTOR / 2))
        return -1;
    const uint8_t *fat = boot + (size_t)reserved * SECTOR;
    if (le16(fat) != (0xff00u | boot[21]) || (le16(fat + 2) & 0x3fff) != 0x3fff)
        return -1;

    share_fat16 parsed = {boot + (size_t)data_start * SECTOR, spc * SECTOR, clusters, NULL};
    struct reader r = {0};
    r.vol = &parsed;
    r.fat = fat;
    if (fats == 2) r.mirror = fat + (size_t)fat_sectors * SECTOR;
    r.claimed = calloc(clusters + 2, sizeof *r.claimed);
    r.chain = malloc(clusters * sizeof *r.chain);
    const int status = r.claimed && r.chain
        ? read_directory(&r, boot + (size_t)root_start * SECTOR, root_slots, NULL, 0, 0, &parsed.root)
        : -1;
    free(r.chain);
    free(r.claimed);
    if (status == 0) *vol = parsed;
    else share_fat16_free(&parsed);
    return status;
}
