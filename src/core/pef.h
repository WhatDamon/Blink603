/* PEF container metadata. The packed segment and loader are interpreted by
 * pef_unpack.c and pef_load.c. */

#ifndef BEBOX_PEF_H
#define BEBOX_PEF_H

#include <stddef.h>
#include <stdint.h>

#define PEF_HEADER_SIZE     0x28u
#define PEF_SECTION_SIZE    0x1cu

/* The first field we read is totalSize, eight bytes into each section record. */
#define PEF_SECTION_BASE    0x30u
#define PEF_LOADER_OFFSET   0x80u
#define PEF_MAX_SECTIONS    16u

/* sectionKind */
#define PEF_KIND_CODE        0u
#define PEF_KIND_UNPACKED    1u
#define PEF_KIND_PACKED      2u
#define PEF_KIND_CONST       3u
#define PEF_KIND_LOADER      4u
#define PEF_KIND_DEBUG       5u
#define PEF_KIND_EXECUTABLE  6u
#define PEF_KIND_EXCEPTION   7u

typedef enum {
    PEF_OK = 0,
    PEF_ERR_TOO_SMALL,
    PEF_ERR_BAD_MAGIC,
    PEF_ERR_BAD_VERSION,
    PEF_ERR_TOO_MANY_SECTIONS,
    PEF_ERR_SECTION_TABLE,
    PEF_ERR_SECTION_RANGE,
} pef_status;

typedef struct {
    uint32_t total_size;
    uint32_t unpacked_size;
    uint32_t packed_size;
    uint32_t container_offset;
    uint8_t  section_kind;
    uint8_t  share_kind;
    uint16_t alignment;
} pef_section;

typedef struct {
    char     tag1[5];
    char     tag2[5];
    char     version[5];
    uint32_t container_version;
    uint16_t section_count;
    uint16_t inst_section_count;
    int      big_endian;

    pef_section section[PEF_MAX_SECTIONS];

    uint32_t loader_offset;
    uint32_t loader_size;
    int      have_loader;

    /* The caller owns the backing buffer. */
    const uint8_t *data;
    size_t         size;
} pef_file;

/* Parse a container header and its section table. Return PEF_OK on success.
 * The buffer must outlive the parsed view. */
pef_status bebox_pef_parse(pef_file *p, const void *buf, size_t len);

const char *bebox_pef_status_text(pef_status st);

/* Return the first section of the given kind, or -1. */
int bebox_pef_find_section(const pef_file *p, uint8_t kind);

/* Return the section offset within the file, or zero for an invalid index. */
uint32_t bebox_pef_section_data(const pef_file *p, unsigned idx);

/* Read a raw big-endian u32 at the given offset from the loader start.
 * Return zero when the field is out of bounds. */
uint32_t bebox_pef_loader_u32(const pef_file *p, uint32_t offset);

/* Emit a summary of container metadata. */
void bebox_pef_dump(const pef_file *p, void (*emit)(const char *line));

#endif /* BEBOX_PEF_H */
