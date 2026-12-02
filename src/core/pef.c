#include "core/pef.h"

#include <stdio.h>
#include <string.h>

/* PEF fields are big-endian on every host. */
static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

const char *bebox_pef_status_text(pef_status st)
{
    switch (st) {
    case PEF_OK:                    return "ok";
    case PEF_ERR_TOO_SMALL:          return "not a PEF container";
    case PEF_ERR_BAD_MAGIC:          return "bad container tag";
    case PEF_ERR_BAD_VERSION:        return "unsupported version";
    case PEF_ERR_TOO_MANY_SECTIONS:  return "too many sections";
    case PEF_ERR_SECTION_TABLE:      return "bad section table";
    case PEF_ERR_SECTION_RANGE:      return "section outside the file";
    default:                         return "unknown";
    }
}

pef_status bebox_pef_parse(pef_file *p, const void *buf, size_t len)
{
    memset(p, 0, sizeof(*p));

    if (!buf || len < PEF_HEADER_SIZE) return PEF_ERR_TOO_SMALL;

    const uint8_t *d = (const uint8_t *)buf;
    p->data = d;
    p->size = len;

    memcpy(p->tag1,    d + 0x00, 4); p->tag1[4]    = '\0';
    memcpy(p->tag2,    d + 0x04, 4); p->tag2[4]    = '\0';
    memcpy(p->version, d + 0x08, 4); p->version[4] = '\0';

    if (memcmp(d, "Joy!", 4) != 0 || memcmp(d + 4, "peff", 4) != 0)
        return PEF_ERR_BAD_MAGIC;

    if (memcmp(d + 8, "pwpc", 4) == 0) {
        p->big_endian = 1;
    } else if (memcmp(d + 8, "m68k", 4) == 0) {
        p->big_endian = 1;
    } else {
        return PEF_ERR_BAD_VERSION;
    }

    p->container_version = rd32(d + 0x0c);

    p->section_count      = rd16(d + 0x20);
    p->inst_section_count = rd16(d + 0x22);

    if (p->section_count > PEF_MAX_SECTIONS)
        return PEF_ERR_TOO_MANY_SECTIONS;

    const size_t need = (size_t)p->section_count * PEF_SECTION_SIZE
                      + PEF_HEADER_SIZE;
    if (len < need) return PEF_ERR_SECTION_TABLE;

    /* Keep the complete section table available even if a payload is truncated. */
    for (unsigned i = 0; i < p->section_count; i++) {
        const uint8_t *b = d + PEF_SECTION_BASE + i * PEF_SECTION_SIZE;

        pef_section *s = &p->section[i];
        s->total_size       = rd32(b + 0x00);
        s->unpacked_size    = rd32(b + 0x04);
        s->packed_size      = rd32(b + 0x08);
        s->container_offset = rd32(b + 0x0c);
        s->section_kind     = b[0x10];
        s->share_kind       = b[0x11];
        s->alignment        = rd16(b + 0x12);
    }

    const int li = bebox_pef_find_section(p, PEF_KIND_LOADER);
    if (li >= 0) {
        p->have_loader    = 1;
        p->loader_offset  = p->section[li].container_offset;
        p->loader_size    = p->section[li].packed_size;
    }

    for (unsigned i = 0; i < p->section_count; i++) {
        const pef_section *s = &p->section[i];
        if (s->container_offset > len) return PEF_ERR_SECTION_RANGE;
        if ((size_t)s->container_offset + s->packed_size > len)
            return PEF_ERR_SECTION_RANGE;
    }

    return PEF_OK;
}

int bebox_pef_find_section(const pef_file *p, uint8_t kind)
{
    for (unsigned i = 0; i < p->section_count; i++)
        if (p->section[i].section_kind == kind) return (int)i;
    return -1;
}

uint32_t bebox_pef_section_data(const pef_file *p, unsigned idx)
{
    if (idx >= p->section_count) return 0;
    return p->section[idx].container_offset;
}

uint32_t bebox_pef_loader_u32(const pef_file *p, uint32_t offset)
{
    if (!p->have_loader) return 0;
    if (offset + 4 > p->loader_size) return 0;

    const size_t at = (size_t)p->loader_offset + offset;
    if (at + 4 > p->size) return 0;

    return rd32(p->data + at);
}

void bebox_pef_dump(const pef_file *p, void (*emit)(const char *line))
{
    char line[256];

    snprintf(line, sizeof(line),
             "pef: '%s%s%s' version %u, %u sections (%u inst)",
             p->tag1, p->tag2, p->version,
             p->container_version, p->section_count, p->inst_section_count);
    emit(line);

    for (unsigned i = 0; i < p->section_count; i++) {
        const pef_section *s = &p->section[i];
        snprintf(line, sizeof(line),
                 "pef: section %u: kind %u, %u bytes at %u "
                 "(%u unpacked, %u total)",
                 i, s->section_kind, s->packed_size, s->container_offset,
                 s->unpacked_size, s->total_size);
        emit(line);
    }

    if (p->have_loader) {
        snprintf(line, sizeof(line),
                 "pef: loader at %u, %u bytes", p->loader_offset,
                 p->loader_size);
        emit(line);
    }
}
