/* Load synthetic PEF code and data through guest-memory callbacks. */

#include "core/pef_load.h"
#include "../support/pef_fixture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        long long g = (long long)(got);                                       \
        long long w = (long long)(want);                                      \
        if (g != w) {                                                        \
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",               \
                    __FILE__, __LINE__, g, w);                               \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

enum {
    GUEST_MEMORY_SIZE = 0x82000,
    GUEST_SENTINEL = 0xa5,
    DEFAULT_DATA_ADDR = 0x80000,
    MOVED_DATA_ADDR = 0x81000,
    GROWN_CODE_SIZE = 0x7d100,
};

typedef struct {
    uint8_t *bytes;
    size_t size;
    unsigned writes;
} fake_mem;

static int fm_write(void *user, uint32_t addr, const void *buf, uint32_t len)
{
    fake_mem *m = user;
    if (addr > m->size || len > m->size - addr) return 0;
    memcpy(m->bytes + addr, buf, len);
    m->writes++;
    return 1;
}

static int fm_read(void *user, uint32_t addr, void *buf, uint32_t len)
{
    fake_mem *m = user;
    if (addr > m->size || len > m->size - addr) return -1;
    memcpy(buf, m->bytes + addr, len);
    return 0;
}

/* Expected guest bytes, including the relocated {PC, TOC} at byte 8 and BSS. */
static const uint8_t loaded_data[PEF_FIXTURE_DATA_TOTAL] = {
    'P', 'E', 'F', '!',
    0, 8, 0, 0x1c,
    0, 0, 0x31, 0x04,
    0, 8, 0, 0x14,
    0, 0, 0x31, 0x0c,
    0, 8, 0, 0x08,
    'T', 'O', 'C', '!',
    0, 8, 0, 0,
};

static void reset_memory(fake_mem *m)
{
    memset(m->bytes, GUEST_SENTINEL, m->size);
    m->writes = 0;
}

static void check_layout(const pef_load_result *r, uint32_t code_size,
                         uint32_t data_addr, uint32_t entry)
{
    CHECK_EQ(r->code_addr, 0x3100);
    CHECK_EQ(r->code_size, code_size);
    CHECK_EQ(r->data_addr, data_addr);
    CHECK_EQ(r->data_size, PEF_FIXTURE_DATA_SIZE);
    CHECK_EQ(r->data_total, PEF_FIXTURE_DATA_TOTAL);
    CHECK_EQ(r->resident, PEF_LOAD_DATA_LIMIT);
    CHECK_EQ(r->entry_ptr, data_addr + PEF_FIXTURE_DESCRIPTOR_OFFSET);
    CHECK_EQ(r->entry_valid, 1);
    CHECK_EQ(r->entry, entry);
    CHECK_EQ(r->toc, data_addr + PEF_FIXTURE_TOC_OFFSET);
}

static void test_injected(const pef_file *p, fake_mem *m)
{
    uint8_t image[PEF_FIXTURE_DATA_SIZE];
    memcpy(image, loaded_data, sizeof image);
    image[0] = 'I';
    /* Pre-relocated data supplies a different entry and must be copied verbatim. */
    pef_fixture_put32(image + PEF_FIXTURE_DESCRIPTOR_OFFSET, 0x310c);
    pef_load_result r;

    reset_memory(m);
    CHECK_EQ(bebox_pef_load(p, image, sizeof image, fm_write, fm_read, m, &r),
             PEF_LOAD_OK);
    check_layout(&r, PEF_FIXTURE_CODE_SIZE, DEFAULT_DATA_ADDR, 0x310c);
    CHECK_EQ(r.data_injected, 1);
    CHECK_EQ(m->writes, 2);
    CHECK(memcmp(m->bytes + 0x3100, pef_fixture_code, PEF_FIXTURE_CODE_SIZE) == 0);
    CHECK(memcmp(m->bytes + DEFAULT_DATA_ADDR, image, sizeof image) == 0);
    CHECK_EQ(m->bytes[DEFAULT_DATA_ADDR - 1], GUEST_SENTINEL);
    CHECK_EQ(m->bytes[DEFAULT_DATA_ADDR + sizeof image], GUEST_SENTINEL);

    reset_memory(m);
    CHECK_EQ(bebox_pef_load(p, image, sizeof image - 1, fm_write, fm_read, m, &r),
             PEF_LOAD_ERR_COMPRESSED);
    CHECK_EQ(m->writes, 1);
    CHECK_EQ(m->bytes[DEFAULT_DATA_ADDR], GUEST_SENTINEL);
}

static void test_unpacked(const pef_file *p, fake_mem *m)
{
    pef_load_result r;

    reset_memory(m);
    CHECK_EQ(bebox_pef_load(p, NULL, 0, fm_write, fm_read, m, &r), PEF_LOAD_OK);
    check_layout(&r, PEF_FIXTURE_CODE_SIZE, DEFAULT_DATA_ADDR, 0x3104);
    CHECK_EQ(r.data_injected, 0);
    CHECK_EQ(m->writes, 2);
    CHECK(memcmp(m->bytes + 0x3100, pef_fixture_code, PEF_FIXTURE_CODE_SIZE) == 0);
    CHECK_EQ(m->bytes[0x3100 + PEF_FIXTURE_CODE_SIZE], GUEST_SENTINEL);
    CHECK(memcmp(m->bytes + DEFAULT_DATA_ADDR, loaded_data, sizeof loaded_data) == 0);
    CHECK_EQ(m->bytes[DEFAULT_DATA_ADDR - 1], GUEST_SENTINEL);
    CHECK_EQ(m->bytes[DEFAULT_DATA_ADDR + sizeof loaded_data], GUEST_SENTINEL);
}

static void test_load_errors(const pef_file *p, uint8_t *buf, fake_mem *m)
{
    pef_load_result r;
    uint8_t untouched[PEF_FIXTURE_DATA_TOTAL];
    memset(untouched, GUEST_SENTINEL, sizeof untouched);

    reset_memory(m);
    CHECK_EQ(bebox_pef_load(p, NULL, 0, NULL, NULL, m, &r), PEF_LOAD_ERR_MEMORY);
    CHECK_EQ(m->writes, 0);

    fake_mem small = {.bytes = m->bytes, .size = 0x4000};
    CHECK_EQ(bebox_pef_load(p, loaded_data, PEF_FIXTURE_DATA_SIZE,
                           fm_write, fm_read, &small, &r), PEF_LOAD_ERR_MEMORY);
    CHECK_EQ(small.writes, 1);

    uint8_t *packed = buf + PEF_FIXTURE_CODE_OFFSET + PEF_FIXTURE_CODE_SIZE;
    packed[0] = 0xa1;  /* Unsupported pattern opcode. */
    reset_memory(m);
    CHECK_EQ(bebox_pef_load(p, NULL, 0, fm_write, fm_read, m, &r),
             PEF_LOAD_ERR_COMPRESSED);
    CHECK_EQ(m->writes, 1);
    CHECK(memcmp(m->bytes + DEFAULT_DATA_ADDR, untouched, sizeof untouched) == 0);
    packed[0] = pef_fixture_packed[0];

    /* Fail late in relocation, after valid blocks have changed the private copy. */
    uint8_t *reloc = buf + PEF_FIXTURE_LOADER_OFFSET + PEF_FIXTURE_RELOC_OFFSET;
    reset_memory(m);
    pef_fixture_put16(reloc + 10, 0xfc00);
    CHECK_EQ(bebox_pef_load(p, NULL, 0, fm_write, fm_read, m, &r),
             PEF_LOAD_ERR_RELOCATION);
    CHECK_EQ(m->writes, 1);
    CHECK(memcmp(m->bytes + DEFAULT_DATA_ADDR, untouched, sizeof untouched) == 0);
    pef_fixture_put16(reloc + 10, 0x4200);

    /* SetPosition reaches the end of the section. The next word cannot fit. */
    reset_memory(m);
    pef_fixture_put16(reloc + 8, PEF_FIXTURE_DATA_TOTAL);
    CHECK_EQ(bebox_pef_load(p, NULL, 0, fm_write, fm_read, m, &r),
             PEF_LOAD_ERR_RELOCATION);
    CHECK_EQ(m->writes, 1);
    CHECK(memcmp(m->bytes + DEFAULT_DATA_ADDR, untouched, sizeof untouched) == 0);
    pef_fixture_put16(reloc + 8, 28);

    CHECK_EQ(strcmp(bebox_pef_load_text(PEF_LOAD_OK), "ok"), 0);
}

static void test_grown_code(fake_mem *m)
{
    const size_t size = PEF_FIXTURE_CODE_OFFSET + GROWN_CODE_SIZE
                        + PEF_FIXTURE_PACKED_SIZE;
    uint8_t *buf = malloc(size);
    CHECK(buf != NULL);
    if (!buf) return;

    pef_fixture_build(buf, GROWN_CODE_SIZE);
    pef_file p;
    const pef_status parse = bebox_pef_parse(&p, buf, size);
    CHECK_EQ(parse, PEF_OK);
    if (parse == PEF_OK) {
        static const uint8_t expected[PEF_FIXTURE_DATA_TOTAL] = {
            'P', 'E', 'F', '!',
            0, 8, 0x10, 0x1c,
            0, 0, 0x31, 0x04,
            0, 8, 0x10, 0x14,
            0, 0, 0x31, 0x0c,
            0, 8, 0x10, 0x08,
            'T', 'O', 'C', '!',
            0, 8, 0x10, 0,
        };
        pef_load_result r;
        reset_memory(m);
        CHECK_EQ(bebox_pef_load(&p, NULL, 0, fm_write, fm_read, m, &r), PEF_LOAD_OK);
        check_layout(&r, GROWN_CODE_SIZE, MOVED_DATA_ADDR, 0x3104);
        CHECK_EQ(r.data_injected, 0);
        CHECK_EQ(m->writes, 2);
        CHECK(memcmp(m->bytes + 0x3100, buf + PEF_FIXTURE_CODE_OFFSET,
                     GROWN_CODE_SIZE) == 0);
        CHECK_EQ(m->bytes[0x3100 + GROWN_CODE_SIZE], GUEST_SENTINEL);
        CHECK_EQ(m->bytes[MOVED_DATA_ADDR - 1], GUEST_SENTINEL);
        CHECK(memcmp(m->bytes + MOVED_DATA_ADDR, expected, sizeof expected) == 0);
        CHECK_EQ(m->bytes[MOVED_DATA_ADDR + sizeof expected], GUEST_SENTINEL);
    }
    free(buf);
}

static void test_extract(void)
{
    static const uint8_t dump[] = {0, 1, 2, 3, 0xa1, 0xb2, 0xc3, 0xd4};
    static const uint8_t expected[] = {0xa1, 0xb2, 0xc3, 0xd4};
    uint8_t *image = NULL;

    CHECK_EQ(bebox_pef_extract_loaded_segment(dump, sizeof dump, 4,
                                              sizeof expected, &image), 0);
    CHECK(image != NULL);
    if (image) {
        CHECK(memcmp(image, expected, sizeof expected) == 0);
        free(image);
    }

    uint8_t sentinel;
    image = &sentinel;
    CHECK_EQ(bebox_pef_extract_loaded_segment(dump, sizeof dump - 1, 4,
                                              sizeof expected, &image), -1);
    CHECK(image == NULL);
}

int main(void)
{
    uint8_t buf[PEF_FIXTURE_SIZE];
    pef_fixture_build(buf, PEF_FIXTURE_CODE_SIZE);
    pef_file p;
    const pef_status parse = bebox_pef_parse(&p, buf, sizeof buf);
    CHECK_EQ(parse, PEF_OK);
    if (parse == PEF_OK) {
        fake_mem memory = {.bytes = malloc(GUEST_MEMORY_SIZE), .size = GUEST_MEMORY_SIZE};
        CHECK(memory.bytes != NULL);
        if (memory.bytes) {
            test_injected(&p, &memory);
            test_unpacked(&p, &memory);
            test_load_errors(&p, buf, &memory);
            test_grown_code(&memory);
            free(memory.bytes);
        }
    }
    test_extract();

    if (failures) {
        fprintf(stderr, "test_pef_load: %d failure(s) of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_pef_load: all %d checks passed\n", checks);
    return 0;
}
