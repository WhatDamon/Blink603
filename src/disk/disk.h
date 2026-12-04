/* Disk and CD media I/O, independent of device register emulation. */

#ifndef BEBOX_DISK_H
#define BEBOX_DISK_H

#include <stdint.h>
#include <stddef.h>

typedef enum {
    BEBOX_MEDIA_NONE = 0,
    BEBOX_MEDIA_DISK,       /* 512-byte sectors. May be writable. */
    BEBOX_MEDIA_CDROM,      /* 2048-byte user data blocks. Read-only. */
} bebox_media_kind;

typedef enum {
    BEBOX_CUE_MODE1_2352 = 0,
    BEBOX_CUE_MODE2_2352,
    BEBOX_CUE_MODE1_2048,
    BEBOX_CUE_MODE_UNKNOWN,
    BEBOX_CUE_MODE2_2336,
    BEBOX_CUE_AUDIO,
} bebox_cue_mode;

#define BEBOX_CD_MAX_TRACKS 99

typedef struct {
    unsigned number;
    unsigned control;              /* Q subchannel control nibble. */
    bebox_cue_mode mode;
    unsigned file_index;
    uint32_t lba, blocks;          /* INDEX 01 and program area in disc sectors. */
    uint64_t file_offset;          /* INDEX 01 in backing-file bytes. */
    uint32_t sector_bytes;
    int data_offset;               /* -1 for audio. */
} bebox_cd_track;

typedef struct bebox_cd_layout bebox_cd_layout;

typedef struct {
    bebox_media_kind kind;
    int              read_only;

    /* Source image path (.cue path for BIN/CUE). */
    char             path[1024];

    /* First data backing handle. With cd_layout it aliases one of its files. */
    void            *fh;
    const uint8_t   *memory;          /* Borrowed disk image. */
    uint8_t         *memory_write;    /* Optional mutable view of the same bytes. */
    int              memory_changed;
    uint64_t         memory_checkpoint_key; /* Identity of a reconstructible base image. */
    uint64_t         read_ops, write_ops;   /* Host activity display, not guest state. */

    uint64_t         size_bytes;
    uint64_t         blocks;          /* Whole logical blocks, rounded down. */
    uint32_t         block_size;

    /* Byte offset of the data track. Zero for a plain image. */
    uint32_t         data_offset;

    bebox_cue_mode   cue_mode;
    uint32_t         sector_bytes;    /* Backing sector size of the cooked view. */
    uint64_t         track_start;     /* CUE INDEX 01 in backing-file sectors. */
    uint64_t         logical_offset;  /* Byte offset of the exposed device view. */

    /* Geometry uses 16 heads and 63 sectors, with cylinders clamped to [1, 0x3fff]. */
    uint32_t         heads, sectors, cylinders;

    /* Error details for compatibility diagnostics. */
    char             err[256];
    int              err_cue_no_track;   /* Readable CUE without a usable data track. */
    int              in_use;            /* Writable image held by another mount. */
    int              err_cue_ref;        /* Could not open the image referenced by the CUE. */

    /* Owned by the opened disk. By-value views borrow it and must not close it.
     * Moving the owning disk by value requires relinquishing the source. */
    bebox_cd_layout *cd_layout;
} bebox_disk;

/* Image suffix matching is case-insensitive. Return 0 on success. */
int  bebox_disk_open(bebox_disk *d, const char *path);
int  bebox_disk_open_read_only(bebox_disk *d, const char *path);
/* A stopped machine can lend each retained lock to one replacement mount.
 * A successfully borrowed entry is cleared from the array. */
typedef struct {
    const bebox_disk **disks;
    size_t count;
} bebox_disk_reuse;
int bebox_disk_open_reusing(bebox_disk *d, const char *path, bebox_disk_reuse *reuse);
/* Explicit CD input: CUE, or a raw/cooked track regardless of its suffix. */
int  bebox_disk_open_cd(bebox_disk *d, const char *path);
void bebox_disk_close(bebox_disk *d);
int bebox_disk_open_memory(bebox_disk *d, const char *name, const uint8_t *data, size_t size);
int bebox_disk_open_writable_memory(bebox_disk *d, const char *name, uint8_t *data, size_t size);

uint64_t bebox_disk_logical_size(const bebox_disk *d);
int bebox_disk_set_ide_view(bebox_disk *d, uint64_t sector_offset);

/* Read a byte range in the logical image. */
int64_t bebox_disk_read_at(bebox_disk *d, uint64_t offset, void *buf, size_t len);

/* Read len bytes starting at the given logical block after applying data_offset. */
int64_t bebox_disk_read(bebox_disk *d, uint64_t block, void *buf, size_t len);

/* Effective layout for a validated multi-track CUE. Counts are zero for media without a
 * track layout. Track descriptors and backing path/handle are borrowed until close. */
unsigned bebox_disk_cd_track_count(const bebox_disk *d);
const bebox_cd_track *bebox_disk_cd_track_at(const bebox_disk *d, unsigned index);
unsigned bebox_disk_cd_file_count(const bebox_disk *d);
int bebox_disk_cd_file_at(const bebox_disk *d, unsigned index, const char **path, void **fh);
uint32_t bebox_disk_cd_leadout(const bebox_disk *d);

/* Whole-disc 2048-byte data access. Audio and gap ranges fail validation. */
int bebox_disk_cd_data_range(const bebox_disk *d, uint64_t lba, uint64_t blocks);
int64_t bebox_disk_cd_read(bebox_disk *d, uint64_t lba, void *buf, size_t len);

/* Write len bytes starting at the given logical block on writable disk media.
 * Return the actual byte count, or -1 on failure. */
int64_t bebox_disk_write(bebox_disk *d, uint64_t block, const void *buf, size_t len);

int bebox_disk_writable(const bebox_disk *d);
/* Persist file-backed writes. Read-only and in-memory media need no sync. */
int bebox_disk_sync(const bebox_disk *d);

/* Parse a CUE without opening its referenced file. */
int bebox_cue_parse(const char *text, bebox_cue_mode *mode,
                    uint64_t *start_sector, char *ref_path, size_t ref_len);

/* Return the user data offset (16, 24 or 0), or -1 for an unknown mode. */
int bebox_cue_data_offset(bebox_cue_mode mode);

/* Convert mm:ss:ff to a sector number. Return -1 on failure. */
int64_t bebox_cue_msf_to_sector(const char *msf);

/* Recognize .iso and .cue case-insensitively. */
int bebox_path_is_cd(const char *path);

#endif /* BEBOX_DISK_H */
