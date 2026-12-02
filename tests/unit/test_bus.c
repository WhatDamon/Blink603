/* Physical address windows and RAM size normalization. */

#include "core/bus.h"
#include "cpu/ppc.h"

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
        unsigned long long g = (unsigned long long)(got);                     \
        unsigned long long w = (unsigned long long)(want);                    \
        if (g != w) {                                                        \
            fprintf(stderr, "FAIL %s:%d: got %llx want %llx\n",               \
                    __FILE__, __LINE__, g, w);                               \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

static void test_round_ram(void)
{
    static const struct { unsigned in, out; } t[] = {
        {   0,  16 }, {   1,  16 }, {   8,  16 }, {  15,  16 },
        {  16,  16 }, {  17,  16 }, {  24,  16 }, {  32,  32 },
        {  33,  32 }, {  47,  32 }, {  48,  48 }, {  49,  48 },
        {  63,  48 }, {  64,  64 }, {  65,  64 }, {  79,  64 },
        {  80,  80 }, {  96,  96 }, { 100,  96 }, { 112, 112 },
        { 128, 128 }, { 144, 144 }, { 160, 160 }, { 200, 192 },
        { 255, 240 }, { 256, 256 }, { 300, 256 },
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        CHECK_EQ(bebus_round_ram(t[i].in), t[i].out);
}

static void test_ram(void)
{
    bebus b;
    CHECK(bebus_init(&b, 32) == 0);
    CHECK_EQ(b.ram_size, 32u << 20);

    uint32_t v;

    CHECK(bebus_write(&b, 0x00000000, 4, 0xdeadbeef) == BEBUS_OK);
    CHECK(bebus_read(&b, 0x00000000, 4, &v) == BEBUS_OK);
    CHECK_EQ(v, 0xdeadbeef);

    /* Last word in 32 MB of RAM. */
    CHECK(bebus_write(&b, 0x01fffffc, 4, 0x11223344) == BEBUS_OK);
    CHECK(bebus_read(&b, 0x01fffffc, 4, &v) == BEBUS_OK);
    CHECK_EQ(v, 0x11223344);

    CHECK(bebus_write(&b, 0x100, 4, 0x11223344) == BEBUS_OK);
    CHECK(bebus_read(&b, 0x100, 1, &v) == BEBUS_OK);
    CHECK_EQ(v, 0x11);
    CHECK(bebus_read(&b, 0x103, 1, &v) == BEBUS_OK);
    CHECK_EQ(v, 0x44);
    CHECK(bebus_read(&b, 0x102, 2, &v) == BEBUS_OK);
    CHECK_EQ(v, 0x3344);

    CHECK(bebus_read(&b, 0x02000000, 4, &v) == BEBUS_UNMAPPED);
    CHECK_EQ(v, 0xffffffff);
    CHECK(bebus_write(&b, 0x02000000, 4, 0x1) == BEBUS_UNMAPPED);
    CHECK_EQ(b.unmapped_writes, 1u);

    CHECK(bebus_read(&b, 0, 3, &v) == BEBUS_BAD_SIZE);
    CHECK(bebus_write(&b, 0, 8, 0) == BEBUS_BAD_SIZE);

    bebus_free(&b);
}

static void test_ram_size_bounds(void)
{
    static const struct { unsigned mb; uint32_t edge; } t[] = {
        { 16,  0x01000000 }, { 32,  0x02000000 },
        { 64,  0x04000000 }, { 128, 0x08000000 },
    };

    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        bebus b;
        CHECK(bebus_init(&b, t[i].mb) == 0);

        uint32_t v;
        CHECK(bebus_write(&b, t[i].edge - 4, 4, 0xdeadbeef) == BEBUS_OK);
        CHECK(bebus_read(&b, t[i].edge - 4, 4, &v) == BEBUS_OK);
        CHECK_EQ(v, 0xdeadbeef);

        CHECK(bebus_read(&b, t[i].edge, 4, &v) == BEBUS_UNMAPPED);
        CHECK_EQ(v, 0xffffffff);

        bebus_free(&b);
    }
}

static void test_windows(void)
{
    bebus b;
    CHECK(bebus_init(&b, 32) == 0);
    uint32_t v;

    static const uint32_t mailbox[] = { 0x7ffff000, 0x7ffff800, 0x7fffffff };
    for (unsigned i = 0; i < 3; i++) {
        CHECK(bebus_read(&b, mailbox[i], 4, &v) == BEBUS_UNMAPPED);
        CHECK_EQ(v, 0);
    }

    /* Original probes read zero from the first 256 bytes of the PCI aperture. */
    CHECK(bebus_read(&b, 0x80000000, 4, &v) == BEBUS_UNMAPPED);
    CHECK_EQ(v, 0);

    CHECK(bebus_read(&b, 0x80000100, 4, &v) == BEBUS_UNMAPPED);
    CHECK_EQ(v, 0xffffffff);
    CHECK(bebus_read(&b, 0x80000800, 4, &v) == BEBUS_UNMAPPED);
    CHECK_EQ(v, 0xffffffff);

    /*
     * The ROM window reads as zero before a ROM is loaded, even though its backing
     * buffer is filled with 0xff.
     */
    CHECK(bebus_read(&b, 0xfff00000, 4, &v) == BEBUS_OK);
    CHECK_EQ(v, 0xffffffff);

    CHECK(bebus_read(&b, 0x40000000, 4, &v) == BEBUS_UNMAPPED);
    CHECK_EQ(v, 0xffffffff);

    bebus_free(&b);
}

static void test_rom(void)
{
    bebus b;
    CHECK(bebus_init(&b, 32) == 0);

    CHECK_EQ(b.rom_present, 0);
    uint32_t v;
    CHECK(bebus_read(&b, BEBUS_RESET_PC, 4, &v) == BEBUS_OK);
    CHECK_EQ(v, 0xffffffff);

    uint8_t img[0x200];
    memset(img, 0, sizeof(img));
    img[0x100] = 0x38; img[0x101] = 0x60; img[0x102] = 0x00; img[0x103] = 0x01;
    CHECK(bebus_set_rom(&b, img, sizeof(img)) == 0);
    CHECK_EQ(b.rom_present, 1);

    CHECK(bebus_read(&b, BEBUS_RESET_PC, 4, &v) == BEBUS_OK);
    CHECK_EQ(v, 0x38600001);

    CHECK(bebus_write(&b, BEBUS_RESET_PC, 4, 0) == BEBUS_ROM_WRITE);
    CHECK(bebus_read(&b, BEBUS_RESET_PC, 4, &v) == BEBUS_OK);
    CHECK_EQ(v, 0x38600001);

    /* Passing NULL selects the ROM-less -hle boot path. */
    CHECK(bebus_set_rom(&b, NULL, 0) == 0);
    CHECK_EQ(b.rom_present, 0);

    bebus_free(&b);
}

static void test_attach_cpu(void)
{
    bebus b;
    ppc_state s;
    CHECK(bebus_init(&b, 32) == 0);

    uint8_t img[BEBUS_ROM_SIZE];
    memset(img, 0, sizeof(img));
    const uint32_t prog[] = { 0x38600042, 0x90600010, 0x80800010 };
    for (unsigned i = 0; i < 3; i++) {
        img[0x100 + i * 4 + 0] = (uint8_t)(prog[i] >> 24);
        img[0x100 + i * 4 + 1] = (uint8_t)(prog[i] >> 16);
        img[0x100 + i * 4 + 2] = (uint8_t)(prog[i] >> 8);
        img[0x100 + i * 4 + 3] = (uint8_t)(prog[i]);
    }
    CHECK(bebus_set_rom(&b, img, sizeof(img)) == 0);

    ppc_reset(&s);
    bebus_attach(&b, &s);

    CHECK_EQ(s.pc, BEBUS_RESET_PC);
    CHECK_EQ(ppc_run(&s, 3), 3u);
    CHECK_EQ(s.gpr[3], 0x42);
    CHECK_EQ(s.gpr[4], 0x42);

    uint32_t v;
    CHECK(bebus_read(&b, 16, 4, &v) == BEBUS_OK);
    CHECK_EQ(v, 0x42);

    bebus_free(&b);
    (void)s;
}

static void test_unmapped_is_tolerant(void)
{
    bebus b;
    ppc_state s;
    CHECK(bebus_init(&b, 32) == 0);

    /*
     * Load from 0x30000000, outside 32 MB of RAM, then check that execution reaches
     * the following instruction.
     */
    uint8_t img[BEBUS_ROM_SIZE];
    memset(img, 0, sizeof(img));
    const uint32_t prog[] = { 0x3c603000,   /* lis r3,0x3000 */
                              0x80830000,   /* lwz r4,0(r3)   */
                              0x38a00007 }; /* li r5,7        */
    for (unsigned i = 0; i < 3; i++) {
        img[0x100 + i * 4 + 0] = (uint8_t)(prog[i] >> 24);
        img[0x100 + i * 4 + 1] = (uint8_t)(prog[i] >> 16);
        img[0x100 + i * 4 + 2] = (uint8_t)(prog[i] >> 8);
        img[0x100 + i * 4 + 3] = (uint8_t)(prog[i]);
    }
    CHECK(bebus_set_rom(&b, img, sizeof(img)) == 0);

    ppc_reset(&s);
    bebus_attach(&b, &s);

    /* The original returns fill bytes for unmapped reads and continues executing. */
    CHECK_EQ(ppc_run(&s, 3), 3u);
    CHECK_EQ(s.gpr[4], 0xffffffff);
    CHECK_EQ(s.gpr[5], 7);

    CHECK(b.unmapped_reads >= 1u);

    bebus_free(&b);
}

int main(void)
{
    test_round_ram();
    test_ram();
    test_ram_size_bounds();
    test_windows();
    test_rom();
    test_attach_cpu();
    test_unmapped_is_tolerant();

    if (failures) {
        fprintf(stderr, "test_bus: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_bus: all %d checks passed\n", checks);
    return 0;
}
