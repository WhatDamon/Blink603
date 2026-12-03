/* Expose a host directory to the guest as a synthesized FAT16 IDE slave.
 * The image lives in memory. Writeback synchronizes changes to the host. */
#ifndef BEBX_CORE_SHARE_H
#define BEBX_CORE_SHARE_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

/* Reserve 32768 free clusters. The -sharefree size determines the cluster
 * size (512 bytes at 16 MiB, 8192 bytes at 256 MiB). Used clusters are
 * added to that reservation. */
#define SHARE_CLUSTERS        32768u
#define SHARE_MIN_CLUSTER     512u
#define SHARE_DEFAULT_MB      256u
#define SHARE_MAX_MB          2048u
#define SHARE_MAX_TOP_ENTRIES 0x400u

typedef struct share_entry share_entry;

typedef struct share_vol {
    char         dir[1024];
    char         img_name[256];
    uint32_t     cluster_bytes;    /* = sharefree MB / 32768 */
    uint32_t     free_clusters;
    uint32_t     used_clusters;
    uint32_t     top_entries;      /* Includes long filename entries. */
    share_entry *root;
    share_entry *baseline;
    int          baseline_ready;
    uint8_t     *img;              /* NULL until the image is built. */
    size_t       img_size;
    uint64_t     checkpoint_key;
    int          is_empty;
    int          too_many;
    int          too_large;
    int          root_bound;
    dev_t        root_device;
    ino_t        root_inode;
} share_vol;

/* Initialize an empty volume without touching the filesystem. */
void share_reset(share_vol *v);

/* Scan the host directory. Return 0 when it is ready to build. On failure,
 * inspect is_empty, too_many, and too_large. */
int  share_scan(share_vol *v, const char *dir, unsigned free_mb);

/* Build the FAT16 image in v->img from the scan results. */
int  share_build(share_vol *v);

/* Merge committed guest FAT16 edits into the directory used to build it.
 * Retain completed writes for retry and defer deletions until writes succeed. */
int  share_writeback(share_vol *v, FILE *out);

/* The log reports total clusters, including both free and used clusters. */
void share_print_summary(const share_vol *v, FILE *out);

void share_free(share_vol *v);

#endif /* BEBX_CORE_SHARE_H */
