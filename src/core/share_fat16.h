#ifndef BEBX_CORE_SHARE_FAT16_H
#define BEBX_CORE_SHARE_FAT16_H

#include <stddef.h>
#include <stdint.h>

typedef struct share_fat_entry {
    char name[256];
    uint32_t size;
    int is_dir;
    uint16_t *clusters; /* FAT cluster IDs in chain order */
    unsigned cluster_count;
    struct share_fat_entry *child, *next;
} share_fat_entry;

typedef struct share_fat16 {
    const uint8_t *data; /* First byte of data cluster 2, borrowed from image */
    unsigned cluster_bytes, clusters;
    share_fat_entry *root; /* First entry in the fixed root directory */
} share_fat16;

/* Parse into an unused or freed volume. Returns 0, or -1 with vol cleared.
 * The caller keeps image alive and unchanged until share_fat16_free(). */
int share_fat16_parse(share_fat16 *vol, const uint8_t *image, size_t length);
void share_fat16_free(share_fat16 *vol);

/* Return the data for an in-range FAT16 cluster ID, or NULL. */
const uint8_t *share_fat16_cluster(const share_fat16 *vol, unsigned cluster);

#endif
