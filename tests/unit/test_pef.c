/* PEF container metadata and bounds checks with a synthetic container. */

#include "core/pef.h"
#include "../support/pef_fixture.h"

#include <stdio.h>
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

static void test_container(void)
{
    uint8_t buf[PEF_FIXTURE_SIZE];
    pef_fixture_build(buf, PEF_FIXTURE_CODE_SIZE);

    pef_file p;
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof buf), PEF_OK);
    CHECK_EQ(strcmp(p.tag1, "Joy!"), 0);
    CHECK_EQ(strcmp(p.tag2, "peff"), 0);
    CHECK_EQ(strcmp(p.version, "pwpc"), 0);
    CHECK_EQ(p.big_endian, 1);
    CHECK_EQ(p.container_version, 1);
    CHECK(p.data == buf);
    CHECK_EQ(p.size, sizeof buf);

    CHECK_EQ(p.section_count, 3);
    CHECK_EQ(p.inst_section_count, 2);

    CHECK_EQ(p.section[0].section_kind, PEF_KIND_CODE);
    CHECK_EQ(p.section[0].total_size, PEF_FIXTURE_CODE_SIZE);
    CHECK_EQ(p.section[0].unpacked_size, PEF_FIXTURE_CODE_SIZE);
    CHECK_EQ(p.section[0].packed_size, PEF_FIXTURE_CODE_SIZE);
    CHECK_EQ(p.section[0].container_offset, PEF_FIXTURE_CODE_OFFSET);
    CHECK_EQ(p.section[0].share_kind, 1);

    CHECK_EQ(p.section[1].section_kind, PEF_KIND_PACKED);
    CHECK_EQ(p.section[1].total_size, PEF_FIXTURE_DATA_TOTAL);
    CHECK_EQ(p.section[1].unpacked_size, PEF_FIXTURE_DATA_SIZE);
    CHECK_EQ(p.section[1].packed_size, PEF_FIXTURE_PACKED_SIZE);
    CHECK_EQ(p.section[1].container_offset,
             PEF_FIXTURE_CODE_OFFSET + PEF_FIXTURE_CODE_SIZE);

    CHECK_EQ(p.section[2].section_kind, PEF_KIND_LOADER);
    CHECK_EQ(p.section[2].total_size, 0);
    CHECK_EQ(p.section[2].unpacked_size, 0);
    CHECK_EQ(p.section[2].packed_size, PEF_FIXTURE_LOADER_SIZE);
    CHECK_EQ(p.section[2].container_offset, PEF_FIXTURE_LOADER_OFFSET);
    CHECK_EQ(p.have_loader, 1);
    CHECK_EQ(p.loader_offset, PEF_FIXTURE_LOADER_OFFSET);
    CHECK_EQ(p.loader_size, PEF_FIXTURE_LOADER_SIZE);

    CHECK_EQ(bebox_pef_find_section(&p, PEF_KIND_CODE), 0);
    CHECK_EQ(bebox_pef_find_section(&p, PEF_KIND_PACKED), 1);
    CHECK_EQ(bebox_pef_find_section(&p, PEF_KIND_LOADER), 2);
    CHECK_EQ(bebox_pef_find_section(&p, PEF_KIND_DEBUG), -1);
    CHECK_EQ(bebox_pef_section_data(&p, 0), PEF_FIXTURE_CODE_OFFSET);
    CHECK_EQ(bebox_pef_section_data(&p, 2), PEF_FIXTURE_LOADER_OFFSET);
    CHECK_EQ(bebox_pef_section_data(&p, 3), 0);
}

static void test_truncated_payload(void)
{
    uint8_t buf[PEF_FIXTURE_SIZE];
    pef_fixture_build(buf, PEF_FIXTURE_CODE_SIZE);
    pef_file p;

    /* All section offsets fit, but the final data byte is missing. */
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof buf - 1), PEF_ERR_SECTION_RANGE);

    /* An intact section table remains readable even when payloads are absent. */
    CHECK_EQ(bebox_pef_parse(&p, buf, 40 + 3 * 28), PEF_ERR_SECTION_RANGE);
    CHECK_EQ(strcmp(p.tag1, "Joy!"), 0);
    CHECK_EQ(strcmp(p.version, "pwpc"), 0);
    CHECK_EQ(p.section_count, 3);
    CHECK_EQ(p.inst_section_count, 2);
    CHECK_EQ(p.section[2].section_kind, PEF_KIND_LOADER);
    CHECK_EQ(p.loader_offset, PEF_FIXTURE_LOADER_OFFSET);
    CHECK_EQ(bebox_pef_loader_u32(&p, 0), 0);
}

static void test_errors(void)
{
    uint8_t buf[64] = {0};
    pef_file p;

    CHECK_EQ(bebox_pef_parse(&p, buf, 0x10), PEF_ERR_TOO_SMALL);
    CHECK_EQ(bebox_pef_parse(&p, NULL, 0x100), PEF_ERR_TOO_SMALL);

    CHECK_EQ(bebox_pef_parse(&p, buf, 0x27), PEF_ERR_TOO_SMALL);
    CHECK_EQ(bebox_pef_parse(&p, buf, 0x28), PEF_ERR_BAD_MAGIC);

    memcpy(buf, "Xoy!", 4);
    memcpy(buf + 4, "peff", 4);
    memcpy(buf + 8, "pwpc", 4);
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof(buf)), PEF_ERR_BAD_MAGIC);

    memcpy(buf, "Joy!", 4);
    memcpy(buf + 8, "xxxx", 4);
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof(buf)), PEF_ERR_BAD_VERSION);

    memcpy(buf + 8, "m68k", 4);
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof(buf)), PEF_OK);
    CHECK_EQ(strcmp(p.version, "m68k"), 0);
    CHECK_EQ(p.big_endian, 1);
    CHECK_EQ(p.have_loader, 0);
    CHECK_EQ(bebox_pef_loader_u32(&p, 0), 0);

    memcpy(buf + 8, "pwpc", 4);
    pef_fixture_put16(buf + 0x20, 17);
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof(buf)), PEF_ERR_TOO_MANY_SECTIONS);

    /*
     * Three section descriptors need 124 bytes including the header. Give the
     * parser only 64.
     */
    pef_fixture_put16(buf + 0x20, 3);
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof(buf)), PEF_ERR_SECTION_TABLE);

    CHECK_EQ(strcmp(bebox_pef_status_text(PEF_OK), "ok"), 0);
    CHECK(strstr(bebox_pef_status_text(PEF_ERR_BAD_MAGIC), "tag") != NULL);
}

static void test_loader_access(void)
{
    uint8_t buf[PEF_FIXTURE_SIZE];
    pef_fixture_build(buf, PEF_FIXTURE_CODE_SIZE);
    pef_file p;
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof buf), PEF_OK);

    CHECK_EQ(bebox_pef_loader_u32(&p, 0), 1);
    CHECK_EQ(bebox_pef_loader_u32(&p, 4), PEF_FIXTURE_DESCRIPTOR_OFFSET);
    CHECK_EQ(bebox_pef_loader_u32(&p, 8), UINT32_MAX);
    CHECK_EQ(bebox_pef_loader_u32(&p, PEF_FIXTURE_LOADER_SIZE - 4), 0x001c4200u);
    CHECK_EQ(bebox_pef_loader_u32(&p, PEF_FIXTURE_LOADER_SIZE - 3), 0);
    CHECK_EQ(bebox_pef_loader_u32(&p, PEF_FIXTURE_LOADER_SIZE), 0);
    CHECK_EQ(bebox_pef_loader_u32(&p, 0xffff), 0);
}

static char dump[16][256];
static int  dump_n;
static void collect(const char *line)
{
    if (dump_n < 16) {
        snprintf(dump[dump_n], sizeof(dump[0]), "%s", line);
        dump_n++;
    }
}

static void test_dump(void)
{
    uint8_t buf[PEF_FIXTURE_SIZE];
    pef_fixture_build(buf, PEF_FIXTURE_CODE_SIZE);
    pef_file p;
    CHECK_EQ(bebox_pef_parse(&p, buf, sizeof buf), PEF_OK);

    dump_n = 0;
    bebox_pef_dump(&p, collect);

    CHECK_EQ(dump_n, 5);
    CHECK(strstr(dump[0], "version 1") != NULL);
    CHECK(strstr(dump[0], "3 sections (2 inst)") != NULL);
    CHECK(strstr(dump[1], "section 0: kind 0") != NULL);
    CHECK(strstr(dump[2], "section 1: kind 2") != NULL);
    CHECK(strstr(dump[3], "section 2: kind 4") != NULL);
    CHECK(strstr(dump[4], "loader at 128") != NULL);
}

int main(void)
{
    test_container();
    test_truncated_payload();
    test_errors();
    test_loader_access();
    test_dump();

    if (failures) {
        fprintf(stderr, "test_pef: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_pef: all %d checks passed\n", checks);
    return 0;
}
