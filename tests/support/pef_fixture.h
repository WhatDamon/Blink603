#ifndef TESTS_SUPPORT_PEF_FIXTURE_H
#define TESTS_SUPPORT_PEF_FIXTURE_H

#include <stdint.h>
#include <string.h>

enum {
    PEF_FIXTURE_LOADER_OFFSET = 0x80,
    PEF_FIXTURE_LOADER_SIZE = 80,
    PEF_FIXTURE_RELOC_OFFSET = 68,  /* Relative to loader start. */
    PEF_FIXTURE_CODE_OFFSET = 0xe0,
    PEF_FIXTURE_ENTRY_OFFSET = 4,
    PEF_FIXTURE_LOOP_OFFSET = 12,
    PEF_FIXTURE_DESCRIPTOR_OFFSET = 8,
    PEF_FIXTURE_TOC_OFFSET = 20,
    PEF_FIXTURE_DATA_SIZE = 32,
    PEF_FIXTURE_DATA_TOTAL = 48,
};

static const uint8_t pef_fixture_code[] = {
    0x60, 0x00, 0x00, 0x00, /* nop (before entry) */
    0x38, 0x60, 0x00, 0x01, /* li r3, 1 */
    0x38, 0xa5, 0x00, 0x01, /* addi r5, r5, 1 */
    0x48, 0x00, 0x00, 0x00, /* b . */
};

static const uint8_t pef_fixture_packed[] = {
    0x3c,                  /* Literal 28 bytes. */
    'P', 'E', 'F', '!',
    0, 0, 0, 28,           /* Data-relative pointer. */
    0, 0, 0, PEF_FIXTURE_ENTRY_OFFSET,
    0, 0, 0, PEF_FIXTURE_TOC_OFFSET,
    0, 0, 0, PEF_FIXTURE_LOOP_OFFSET,
    0, 0, 0, PEF_FIXTURE_DESCRIPTOR_OFFSET,
    'T', 'O', 'C', '!',
    0x04,                  /* Four zero bytes, relocated to the data base. */
};

enum {
    PEF_FIXTURE_CODE_SIZE = sizeof pef_fixture_code,
    PEF_FIXTURE_PACKED_SIZE = sizeof pef_fixture_packed,
    PEF_FIXTURE_SIZE = PEF_FIXTURE_CODE_OFFSET + PEF_FIXTURE_CODE_SIZE
                     + PEF_FIXTURE_PACKED_SIZE,
};

static inline void pef_fixture_put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static inline void pef_fixture_put32(uint8_t *p, uint32_t value)
{
    pef_fixture_put16(p, (uint16_t)(value >> 16));
    pef_fixture_put16(p + 2, (uint16_t)value);
}

static inline void pef_fixture_section(uint8_t *p, uint32_t total,
                                       uint32_t unpacked, uint32_t packed,
                                       uint32_t offset, uint8_t kind)
{
    pef_fixture_put32(p, UINT32_MAX);  /* No section name. */
    pef_fixture_put32(p + 8, total);
    pef_fixture_put32(p + 12, unpacked);
    pef_fixture_put32(p + 16, packed);
    pef_fixture_put32(p + 20, offset);
    p[24] = kind;
    p[25] = 1;  /* Process share. */
    p[26] = 2;  /* Alignment exponent (4 bytes). */
}

/* code_size may include zero padding after the program. The caller provides
 * PEF_FIXTURE_CODE_OFFSET + code_size + PEF_FIXTURE_PACKED_SIZE bytes. */
static inline void pef_fixture_build(uint8_t *buf, uint32_t code_size)
{
    const uint32_t data_offset = PEF_FIXTURE_CODE_OFFSET + code_size;
    memset(buf, 0, data_offset + PEF_FIXTURE_PACKED_SIZE);
    memcpy(buf, "Joy!peffpwpc", 12);
    pef_fixture_put32(buf + 12, 1);
    pef_fixture_put16(buf + 32, 3);
    pef_fixture_put16(buf + 34, 2);

    pef_fixture_section(buf + 40, code_size, code_size, code_size,
                        PEF_FIXTURE_CODE_OFFSET, 0);  /* Code. */
    pef_fixture_section(buf + 68, PEF_FIXTURE_DATA_TOTAL,
                        PEF_FIXTURE_DATA_SIZE, PEF_FIXTURE_PACKED_SIZE,
                        data_offset, 2);  /* Pattern-initialized data. */
    pef_fixture_section(buf + 96, 0, 0, PEF_FIXTURE_LOADER_SIZE,
                        PEF_FIXTURE_LOADER_OFFSET, 4);  /* Loader. */

    uint8_t *loader = buf + PEF_FIXTURE_LOADER_OFFSET;
    pef_fixture_put32(loader, 1);  /* Main descriptor is in section 1. */
    pef_fixture_put32(loader + 4, PEF_FIXTURE_DESCRIPTOR_OFFSET);
    pef_fixture_put32(loader + 8, UINT32_MAX);   /* No init function. */
    pef_fixture_put32(loader + 16, UINT32_MAX);  /* No term function. */
    pef_fixture_put32(loader + 32, 1);  /* One relocation header. */
    pef_fixture_put32(loader + 36, PEF_FIXTURE_RELOC_OFFSET);
    pef_fixture_put32(loader + 40, PEF_FIXTURE_LOADER_SIZE); /* Empty strings. */
    pef_fixture_put32(loader + 44, PEF_FIXTURE_LOADER_SIZE); /* Empty exports. */

    static const uint16_t reloc[] = {
        0x0041,         /* Skip one word, then relocate one by the data base. */
        0x4600,         /* Relocate a pair by the code and data bases. */
        0x9000,         /* Repeat the pair relocation once. */
        0xa000, 0x001c, /* Set position to byte 28, leaving "TOC!" alone. */
        0x4200,         /* Relocate one word by the data base. */
    };
    pef_fixture_put16(loader + 56, 1);  /* Relocate section 1. */
    pef_fixture_put32(loader + 60, sizeof reloc / sizeof reloc[0]);
    for (unsigned i = 0; i < sizeof reloc / sizeof reloc[0]; ++i)
        pef_fixture_put16(loader + PEF_FIXTURE_RELOC_OFFSET + 2 * i, reloc[i]);

    memcpy(buf + PEF_FIXTURE_CODE_OFFSET, pef_fixture_code, sizeof pef_fixture_code);
    memcpy(buf + data_offset, pef_fixture_packed, sizeof pef_fixture_packed);
}

#endif
