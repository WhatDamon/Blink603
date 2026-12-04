/*
 * VGA reset values, port responses and register behavior come from original Cirrus
 * probes.
 */

#include "core/vga.h"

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

static char  dump_lines[8][512];
static int   dump_n;
static void  collect(const char *line)
{
    if (dump_n < 8) {
        snprintf(dump_lines[dump_n], sizeof(dump_lines[0]), "%s", line);
        dump_n++;
    }
}

/*
 * At 0x43d0c0, the original maps SR6 writes to 0x12 when (val & 0x17) == 0x12 and
 * to 0x0f otherwise.
 */
/* The original CRTC data handler at 0x43d0c0 ignores indices 0x24-0x27. */
static void test_cr_skipped_indices(void)
{
    vga_dev v = {0};
    static const uint8_t skip[] = { 0x24, 0x25, 0x26, 0x27 };

    for (unsigned i = 0; i < sizeof skip; i++) {
        /* Check that writes preserve the reset values. CR 0x27 resets to 0xa8. */
        vga_reset(&v);
        const uint8_t before = v.cr[skip[i]];
        vga_io_write(&v, VGA_CRTC_INDEX2, skip[i]);
        vga_io_write(&v, VGA_CRTC_DATA2, 0xa5);
        CHECK_EQ(v.cr[skip[i]], before);
    }

    vga_reset(&v);
    vga_io_write(&v, VGA_CRTC_INDEX2, 0x23);
    vga_io_write(&v, VGA_CRTC_DATA2, 0xa5);
    CHECK_EQ(v.cr[0x23], 0xa5);

    vga_io_write(&v, VGA_CRTC_INDEX2, 0x28);
    vga_io_write(&v, VGA_CRTC_DATA2, 0xa5);
    CHECK_EQ(v.cr[0x28], 0xa5);
}

static void test_sr6_special(void)
{
    vga_dev v = {0};
    static const struct { uint8_t wr, want; } t[] = {
        { 0xa5, 0x0f }, { 0x12, 0x12 }, { 0x00, 0x0f }, { 0x0f, 0x0f },
        { 0x98, 0x0f }, { 0x99, 0x0f }, { 0x02, 0x0f }, { 0x32, 0x12 },
    };

    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        vga_reset(&v);
        vga_io_write(&v, VGA_SEQ_INDEX, 0x06);
        vga_io_write(&v, VGA_SEQ_DATA, t[i].wr);
        CHECK_EQ(v.sr[6], t[i].want);
    }

    vga_reset(&v);
    CHECK_EQ(v.sr[6], 0x0f);
}

static void test_claims(void)
{
    CHECK(vga_claims(0x3c0)); CHECK(vga_claims(0x3c1));
    CHECK(vga_claims(0x3c2)); CHECK(vga_claims(0x3c4));
    CHECK(vga_claims(0x3c5)); CHECK(vga_claims(0x3c6));
    CHECK(vga_claims(0x3c7)); CHECK(vga_claims(0x3c8));
    CHECK(vga_claims(0x3c9)); CHECK(vga_claims(0x3ce));
    CHECK(vga_claims(0x3cf)); CHECK(vga_claims(0x3b4));
    CHECK(vga_claims(0x3b5)); CHECK(vga_claims(0x3d4));
    CHECK(vga_claims(0x3d5)); CHECK(vga_claims(0x3ba));
    CHECK(vga_claims(0x3ca)); CHECK(vga_claims(0x3da));

    CHECK(!vga_claims(0x3e0));
    CHECK(!vga_claims(0x1f7));
    CHECK(!vga_claims(0x60));
}

static void test_reset_baseline(void)
{
    static const uint8_t want_sr[32] = {
        0x00,0x00,0x00,0x00,0x00,0x00,0x0f,0x00,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x98,
        0x00,0x00,0x00,0x00,0x00,0x03,0x00,0x20,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x22,
    };
    static const uint8_t want_gr[16] = {
        0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x00,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    };

    vga_dev v;
    v.vram = NULL; v.vram_size = 0; v.vram_reads = 0; v.vram_writes = 0;
    vga_reset(&v);

    CHECK_EQ(memcmp(v.sr, want_sr, sizeof(want_sr)), 0);
    CHECK_EQ(memcmp(v.gr, want_gr, sizeof(want_gr)), 0);
    CHECK_EQ(v.misc, 0x01);
    CHECK_EQ(v.cr[39], 0xa8);

    for (unsigned i = 0; i < 39; i++) CHECK_EQ(v.cr[i], 0x00);
    for (unsigned i = 0; i < VGA_AR_COUNT; i++) CHECK_EQ(v.ar[i], 0x00);

    CHECK_EQ(v.status_mono, 0xff);
    CHECK_EQ(v.status_color, 0);
}

static void test_register_independence(void)
{
    vga_dev v;
    v.vram = NULL; v.vram_size = 0; v.vram_reads = 0; v.vram_writes = 0;
    vga_reset(&v);

    vga_io_write(&v, VGA_SEQ_INDEX, 0x07);
    vga_io_write(&v, VGA_SEQ_DATA, 0x98);
    CHECK_EQ(v.sr[7], 0x98);
    CHECK_EQ(v.sr[6], 0x0f);
    CHECK_EQ(v.sr[15], 0x98);

    vga_io_write(&v, VGA_CRTC_INDEX2, 0x11);
    vga_io_write(&v, VGA_CRTC_DATA2, 0x0e);
    CHECK_EQ(v.cr[0x11], 0x0e);
    CHECK_EQ(v.cr[39], 0xa8);

    vga_io_write(&v, VGA_GFX_INDEX, 0x05);
    vga_io_write(&v, VGA_GFX_DATA, 0x40);
    CHECK_EQ(v.gr[5], 0x40);
    CHECK_EQ(v.gr[6], 0x05);

    /* The attribute controller alternates index and data writes on port 0x3c0. */
    vga_io_write(&v, VGA_ATTR_INDEX, 0x00);
    vga_io_write(&v, VGA_ATTR_INDEX, 0x20);
    CHECK_EQ(v.ar[0], 0x20);

    vga_io_write(&v, VGA_MISC_OUT, 0x67);
    CHECK_EQ(v.misc, 0x67);
}

static void test_index_data_pairs(void)
{
    vga_dev v;
    v.vram = NULL; v.vram_size = 0; v.vram_reads = 0; v.vram_writes = 0;
    vga_reset(&v);

    vga_io_write(&v, VGA_SEQ_INDEX, 0x03);
    vga_io_write(&v, VGA_SEQ_DATA, 0x55);

    uint8_t idx = 0, dat = 0;
    vga_io_read(&v, VGA_SEQ_INDEX, &idx);
    vga_io_read(&v, VGA_SEQ_DATA, &dat);
    CHECK_EQ(idx, 0x03);
    CHECK_EQ(dat, 0x55);

    vga_io_write(&v, VGA_GFX_INDEX, 0x08);
    vga_io_write(&v, VGA_GFX_DATA, 0xaa);
    vga_io_read(&v, VGA_GFX_INDEX, &idx);
    vga_io_read(&v, VGA_GFX_DATA, &dat);
    CHECK_EQ(idx, 0x08);
    CHECK_EQ(dat, 0xaa);

    /*
     * The original ignores writes to the monochrome CRTC pair 0x3b4/0x3b5. The
     * color pair 0x3d4/0x3d5 is active.
     */
    vga_io_write(&v, VGA_CRTC_INDEX, 0x0a);
    vga_io_write(&v, VGA_CRTC_DATA, 0x77);
    CHECK_EQ(v.cr[0x0a], 0x00);

    vga_io_write(&v, VGA_CRTC_INDEX2, 0x0a);
    vga_io_write(&v, VGA_CRTC_DATA2, 0x77);
    CHECK_EQ(v.cr[0x0a], 0x77);
}

static void test_status_ports(void)
{
    vga_dev v;
    v.vram = NULL; v.vram_size = 0; v.vram_reads = 0; v.vram_writes = 0;
    vga_reset(&v);

    uint8_t a = 0, b = 0, c = 0;
    vga_io_read(&v, VGA_STATUS_MONO,  &a);
    vga_io_read(&v, VGA_STATUS_COLOR, &b);
    vga_io_read(&v, VGA_STATUS_CGA,   &c);

    CHECK_EQ(a, 0xff);
    CHECK_EQ(b, 0x09);
    CHECK_EQ(c, 0xff);   /* Port 0x3ca shares its value with the monochrome status port. */
}

/* ---------------- DAC ---------------- */

static void test_dac(void)
{
    vga_dev v;
    v.vram = NULL; v.vram_size = 0; v.vram_reads = 0; v.vram_writes = 0;
    vga_reset(&v);

    vga_io_write(&v, VGA_DAC_MASK, 0xff);
    vga_io_write(&v, VGA_DAC_WRITE, 0x10);
    CHECK_EQ(v.pal_mask, 0xff);
    CHECK_EQ(v.dac_write, 0x10);

    uint8_t m = 0, w = 0;
    vga_io_read(&v, VGA_DAC_MASK, &m);
    vga_io_read(&v, VGA_DAC_WRITE, &w);
    CHECK_EQ(m, 0xff);
    CHECK_EQ(w, 0x10);
    vga_io_write(&v, VGA_DAC_DATA, 12);
    vga_io_write(&v, VGA_DAC_DATA, 25);
    vga_io_write(&v, VGA_DAC_DATA, 38);
    CHECK_EQ(v.dac_write, 0x11);
    CHECK_EQ(v.palette[0x10][0], 12);
    CHECK_EQ(v.palette[0x10][1], 25);
    CHECK_EQ(v.palette[0x10][2], 38);
    vga_io_write(&v, VGA_DAC_READ, 0x10);
    vga_io_read(&v, VGA_DAC_DATA, &m);
    CHECK_EQ(m, 12);
    vga_io_read(&v, VGA_DAC_DATA, &m);
    CHECK_EQ(m, 25);
    vga_io_read(&v, VGA_DAC_DATA, &m);
    CHECK_EQ(m, 38);
    CHECK_EQ(v.dac_read, 0x11);
}

static void test_vram_enable(void)
{
    vga_dev v;
    v.vram = NULL; v.vram_size = 0; v.vram_reads = 0; v.vram_writes = 0;
    vga_reset(&v);
    CHECK(vga_alloc_vram(&v) == 0);

    /* SR7[0] only affects the legacy VGA window in Win32. */
    uint8_t b = 0;
    vga_io_write(&v, VGA_SEQ_INDEX, 0x07);
    vga_io_write(&v, VGA_SEQ_DATA, 0x98);
    vga_vram_write(&v, 0x100, 0x27);
    vga_vram_read(&v, 0x100, &b);
    CHECK_EQ(b, 0x27);
    vga_vram_write(&v, 0x100, 0x56);
    vga_io_write(&v, VGA_SEQ_DATA, 0x99);
    vga_vram_read(&v, 0x100, &b);
    CHECK_EQ(b, 0x56);

    vga_vram_read(&v, 0x02000000, &b);
    CHECK_EQ(b, 0xff);

    vga_free(&v);
}

/* Windows v1.0 exposes the same VRAM through four byte-order apertures. */
static void test_vram_apertures(void)
{
    vga_dev v = {0};
    vga_reset(&v);
    CHECK(vga_alloc_vram(&v) == 0);
    vga_io_write(&v, VGA_SEQ_INDEX, 7);
    vga_io_write(&v, VGA_SEQ_DATA, 1);

    const uint8_t expected[4][4] = {
        {0x12, 0x34, 0x56, 0x78}, {0x34, 0x12, 0x78, 0x56},
        {0x78, 0x56, 0x34, 0x12}, {0x12, 0x34, 0x56, 0x78}
    };
    for (unsigned lane = 0; lane < 4; lane++)
        vga_vram_write(&v, 0x100 + lane, expected[0][lane]);
    for (unsigned window = 0; window < 4; window++) {
        for (unsigned lane = 0; lane < 4; lane++) {
            uint8_t actual = 0;
            vga_vram_read(&v, (window << 22) + 0x100 + lane, &actual);
            CHECK_EQ(actual, expected[window][lane]);
        }
    }
    vga_vram_write(&v, 0x400100, 0x98);
    vga_vram_write(&v, 0x800100, 0xfe);
    uint8_t actual = 0;
    vga_vram_read(&v, 0x101, &actual);
    CHECK_EQ(actual, 0x98);
    vga_vram_read(&v, 0x103, &actual);
    CHECK_EQ(actual, 0xfe);
    vga_free(&v);
}

static void test_dump(void)
{
    vga_dev v;
    v.vram = NULL; v.vram_size = 0; v.vram_reads = 0; v.vram_writes = 0;
    vga_reset(&v);

    dump_n = 0;
    vga_dump(&v, collect);

    CHECK_EQ(dump_n, 6);
    CHECK_EQ(strcmp(dump_lines[0], "vga: misc=01 bar0=00000000 cmd=0000"), 0);
    CHECK_EQ(strcmp(dump_lines[1],
        "  sr: 00 00 00 00 00 00 0f 00 00 00 00 00 00 00 00 98"
        " 00 00 00 00 00 03 00 20 00 00 00 00 00 00 00 22"), 0);
    CHECK_EQ(strcmp(dump_lines[2],
        "  cr: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00"
        " 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00"
        " 00 00 00 00 00 00 00 a8"), 0);
    CHECK_EQ(strcmp(dump_lines[3],
        "  gr: 00 00 00 00 00 00 05 00 00 00 00 00 00 00 00 00"), 0);
    CHECK_EQ(strcmp(dump_lines[4],
        "  ar: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00"
        " 00 00 00 00 00"), 0);
    CHECK_EQ(strcmp(dump_lines[5],
        "  hdr=00 pal0=000000 pal1=000000 pal255=000000"), 0);
}

static void test_foreign_ports(void)
{
    vga_dev v;
    v.vram = NULL; v.vram_size = 0; v.vram_reads = 0; v.vram_writes = 0;
    vga_reset(&v);

    CHECK_EQ(vga_io_write(&v, 0x3e0, 0xff), 0);
    CHECK_EQ(vga_io_write(&v, 0x1f7, 0xff), 0);

    uint8_t b = 0xcc;
    CHECK_EQ(vga_io_read(&v, 0x3e0, &b), 0);
    CHECK_EQ(b, 0xcc);
}

/*
 * Scanout cases cover register-derived dimensions and pixel layout. The original
 * dump does not expose a mode field.
 */
static void test_scanout(void)
{
    vga_dev v;
    vga_mode m;

    memset(&v, 0, sizeof v);
    vga_reset(&v);
    CHECK(vga_alloc_vram(&v) == 0);

    /*
     * Horizontal size is (0x4f + 1) * 8. The vertical overflow bit raises 224 lines
     * to 480.
     */
    v.cr[0x01] = 0x4f;
    v.cr[0x12] = 0xdf;
    v.cr[0x07] = 0x02;
    v.cr[0x13] = 80;
    v.sr[7] = 0x11;
    CHECK(vga_mode_of(&v, &m) == 0);
    CHECK(m.width == 640);
    CHECK(m.height == 480);
    CHECK(m.bpp == 8);
    CHECK(m.stride == 640);

    v.sr[7] = 0x17;
    vga_io_write(&v, VGA_DAC_MASK, 0xff);
    uint8_t mask = 0;
    for (unsigned i = 0; i < 4; ++i) {
        vga_io_read(&v, VGA_DAC_MASK, &mask);
        CHECK_EQ(mask, 0xff);
    }
    vga_io_write(&v, VGA_DAC_MASK, 0xc1);
    CHECK(vga_mode_of(&v, &m) == 0 && m.bpp == 16);
    v.sr[7] = 0x19;
    v.cr[0x13] = 0xa0;
    CHECK(vga_mode_of(&v, &m) == 0 && m.bpp == 32);
    CHECK_EQ(m.stride, 2560);

    /* Expand each six-bit DAC component by shifting left two bits. */
    memset(&v, 0, sizeof v);
    vga_reset(&v);
    CHECK(vga_alloc_vram(&v) == 0);
    v.cr[0x01] = 0x01; v.cr[0x12] = 0x00; v.cr[0x07] = 0x00;
    v.cr[0x13] = 2;    v.sr[7] = 1;
    CHECK(vga_mode_of(&v, &m) == 0);
    CHECK(m.width == 16 && m.height == 1 && m.stride == 16);
    v.palette[3][0] = 0x3f;
    v.palette[3][1] = 0x00;
    v.palette[3][2] = 0x00;
    v.vram[0] = 3;
    {
        uint32_t px[16];
        CHECK(vga_render(&v, &m, px) == 0);
        CHECK(px[0] == 0xffff0000u);
    }

    /* 16bpp: 0xf800 = r=0x1f,g=0,b=0 */
    v.cr[0x13] = 4; v.sr[7] = 7;
    for (unsigned i = 0; i < 4; ++i) vga_io_read(&v, VGA_DAC_MASK, &mask);
    vga_io_write(&v, VGA_DAC_MASK, 0xc1);
    CHECK(vga_mode_of(&v, &m) == 0);
    v.vram[0] = 0x00; v.vram[1] = 0xf8;
    {
        uint32_t px[16];
        CHECK(vga_render(&v, &m, px) == 0);
        CHECK(((px[0] >> 16) & 0xff) == 0xff);
        CHECK((px[0] & 0xffff) == 0);
    }

    /* 32-bit scanout reads B,G,R,X and doubles the programmed stride. */
    v.cr[0x13] = 4; v.sr[7] = 9;
    CHECK(vga_mode_of(&v, &m) == 0 && m.bpp == 32);
    v.vram[0] = 0x33; v.vram[1] = 0x22; v.vram[2] = 0x11; v.vram[3] = 0x88;
    {
        uint32_t px[16];
        CHECK(vga_render(&v, &m, px) == 0);
        CHECK(px[0] == 0xff112233u);
    }

    /* The maximum encoded width, (0xff + 1) * 8, is valid. */
    v.cr[0x01] = 0xff; v.cr[0x12] = 0xff; v.cr[0x07] = 0x00;
    CHECK(vga_mode_of(&v, &m) == 0);
    CHECK(m.width == 2048);
    CHECK(m.height == 256);

    /* The zero-register mode still produces a valid 8x1 scanout. */
    memset(&v, 0, sizeof v);
    vga_reset(&v);
    CHECK(vga_alloc_vram(&v) == 0);
    CHECK(vga_mode_of(&v, &m) == 0);

    vga_free(&v);
}

static void write_gr(vga_dev *v, uint8_t index, uint8_t value)
{
    vga_io_write(v, VGA_GFX_INDEX, index);
    vga_io_write(v, VGA_GFX_DATA, value);
}

static void test_blt_color_expand(void)
{
    vga_dev v = {0};
    vga_reset(&v);
    CHECK(vga_alloc_vram(&v) == 0);
    v.vram[0] = 0xa0;
    v.vram[1] = 0x40;
    write_gr(&v, 0x00, 0x12);
    write_gr(&v, 0x01, 0xb4);
    write_gr(&v, 0x20, 3);       /* four output bytes */
    write_gr(&v, 0x22, 1);       /* two rows */
    write_gr(&v, 0x24, 8);       /* destination pitch */
    write_gr(&v, 0x28, 0x40);
    write_gr(&v, 0x30, 0x80);
    write_gr(&v, 0x32, 0x0d);    /* copy */
    write_gr(&v, 0x31, 2);
    const uint8_t first[] = {0xb4, 0x12, 0xb4, 0x12};
    const uint8_t second[] = {0x12, 0xb4, 0x12, 0x12};
    CHECK(memcmp(v.vram + 0x40, first, sizeof first) == 0);
    CHECK(memcmp(v.vram + 0x48, second, sizeof second) == 0);
    CHECK_EQ(v.vram[0x44], 0);
    vga_free(&v);
}

static void test_blt_patterns(void)
{
    vga_dev v = {0};
    vga_reset(&v);
    if (vga_alloc_vram(&v) != 0) { CHECK(0); return; }
    for (unsigned i = 0; i < 256; ++i) v.vram[0x1000 + i] = (uint8_t)(i * 5 + 13);
    const uint8_t tile[] = {0xa0, 0x41, 0x82, 0x44, 0x88, 0x10, 0x20, 0x11};
    memcpy(v.vram + 0x1400, tile, sizeof tile);
    write_gr(&v, 0x00, 0x71);
    write_gr(&v, 0x01, 0x23);
    write_gr(&v, 0x20, 39);
    write_gr(&v, 0x22, 9);
    write_gr(&v, 0x24, 64);
    write_gr(&v, 0x29, 0x40);
    write_gr(&v, 0x32, 0x0d);

    write_gr(&v, 0x2c, 0x23);
    write_gr(&v, 0x2d, 0x10);
    write_gr(&v, 0x30, 0x60);
    write_gr(&v, 0x31, 2);
    /* Win32's 24-bit pattern uses 32-byte rows and repeats after 24 bytes. */
    for (unsigned y = 0; y < 10; ++y) {
        const unsigned source = 0x1020 + ((y + 3) & 7) * 32;
        for (unsigned x = 0; x < 40; ++x)
            CHECK_EQ(v.vram[0x4000 + 64 * y + x], v.vram[source + x % 24]);
    }

    memset(v.vram + 0x4000, 0xdd, 640);
    write_gr(&v, 0x2c, 3);
    write_gr(&v, 0x2d, 0x14);
    write_gr(&v, 0x30, 0xc8);
    write_gr(&v, 0x31, 2);
    for (unsigned y = 0; y < 10; ++y) {
        const unsigned bits = tile[(y + 3) & 7];
        for (unsigned x = 0; x < 40; ++x)
            CHECK_EQ(v.vram[0x4000 + 64 * y + x], bits & (0x80u >> (x & 7)) ? 0x23 : 0xdd);
    }
    write_gr(&v, 0x33, 6);  /* Solid fill also works with reversed component selection. */
    write_gr(&v, 0x31, 2);
    CHECK_EQ(v.vram[0x4000], 0x23);
    CHECK_EQ(v.vram[0x4027], 0x23);
    CHECK_EQ(v.vram[0x4028], 0xdd);
    vga_free(&v);
}

static void test_blt_host_upload(void)
{
    vga_dev v = {0};
    vga_reset(&v);
    if (vga_alloc_vram(&v) != 0) { CHECK(0); return; }
    v.sr[7] = 1;
    memset(v.vram + 0x1000, 0xcc, 32);
    write_gr(&v, 0x20, 4);
    write_gr(&v, 0x22, 1);
    write_gr(&v, 0x24, 16);
    write_gr(&v, 0x29, 0x10);
    write_gr(&v, 0x30, 4);
    write_gr(&v, 0x32, 0x0d);
    write_gr(&v, 0x31, 2);
    uint8_t status = 0;
    vga_io_read(&v, VGA_GFX_DATA, &status);
    CHECK_EQ(status, 0x0b);
    const uint8_t source[] = {0x10, 0x20, 0x30, 0x40, 0x50, 0xaa, 0xbb, 0xcc,
                              0xa0, 0xb0, 0xc0, 0xd0, 0xe0, 0xdd, 0xee, 0};
    for (unsigned i = 0; i < sizeof source; ++i) {
        vga_vram_write(&v, 0x800000 + (i ^ 3), source[i]);
        if (i == 4) CHECK_EQ(v.vram[0x1000], 0xcc);
        if (i == 7) CHECK_EQ(v.vram[0x1000], 0x10);
    }
    vga_io_read(&v, VGA_GFX_DATA, &status);
    CHECK_EQ(status, 0);
    CHECK(memcmp(v.vram + 0x1000, source, 5) == 0);
    CHECK(memcmp(v.vram + 0x1010, source + 8, 5) == 0);
    CHECK_EQ(v.vram[0x1005], 0xcc);
    CHECK_EQ(v.vram[0x1015], 0xcc);
    vga_free(&v);
}

static void test_blt_linear_copy(void)
{
    vga_dev v = {0};
    vga_reset(&v);
    if (vga_alloc_vram(&v) != 0) { CHECK(0); return; }
    const uint8_t source[] = {0xa0, 0xb1, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
    memcpy(v.vram + 0x1000, source, sizeof source);
    write_gr(&v, 0x20, 7);
    write_gr(&v, 0x28, 2);
    write_gr(&v, 0x29, 0x10);
    write_gr(&v, 0x2d, 0x10);
    write_gr(&v, 0x32, 0x0d);
    write_gr(&v, 0x31, 2);
    CHECK(memcmp(v.vram + 0x1002, source, sizeof source) == 0);

    memcpy(v.vram + 0x2000, source, sizeof source);
    memset(v.vram + 0x2010, 0xcc, sizeof source);
    write_gr(&v, 0x28, 0x10);
    write_gr(&v, 0x29, 0x20);
    write_gr(&v, 0x2d, 0x20);
    write_gr(&v, 0x30, 0x18);
    write_gr(&v, 0x34, 0xa0);
    write_gr(&v, 0x35, 0xb1);
    write_gr(&v, 0x31, 2);
    CHECK_EQ(v.vram[0x2010], 0xcc);
    CHECK_EQ(v.vram[0x2011], 0xcc);
    CHECK(memcmp(v.vram + 0x2012, source + 2, sizeof source - 2) == 0);
    vga_free(&v);
}

static void test_linear_color_expand(void)
{
    vga_dev v = {0};
    vga_reset(&v);
    if (vga_alloc_vram(&v) != 0) { CHECK(0); return; }
    v.sr[7] = 1;
    vga_vram_write(&v, 0x200, 0xdd);
    write_gr(&v, 0x0b, 2);
    vga_vram_write(&v, 0x200, 0xa5);
    uint8_t byte = 0;
    vga_vram_read(&v, 0x200, &byte);
    CHECK_EQ(byte, 0xa5);
    CHECK_EQ(v.vram[0x1000], 0xa5);
    CHECK_EQ(v.vram[0x200], 0xdd);

    memset(v.vram + 0x2000, 0xdd, 32);
    write_gr(&v, 0, 0x31);
    write_gr(&v, 1, 0x72);
    write_gr(&v, 0x10, 0xab);
    write_gr(&v, 0x11, 0xc4);
    write_gr(&v, 5, 4);
    write_gr(&v, 0x0b, 0x14);
    vga_vram_write(&v, 0x200, 0xa5);
    CHECK_EQ(v.vram[0x2000], 0x72);
    CHECK_EQ(v.vram[0x2001], 0xc4);
    CHECK_EQ(v.vram[0x2002], 0xdd);
    write_gr(&v, 5, 5);
    vga_vram_write(&v, 0x200, 0xa5);
    const uint8_t expected[] = {0x72, 0xc4, 0x31, 0xab, 0x72, 0xc4, 0x31, 0xab,
                                0x31, 0xab, 0x72, 0xc4, 0x31, 0xab, 0x72, 0xc4};
    CHECK(memcmp(v.vram + 0x2000, expected, sizeof expected) == 0);
    CHECK_EQ(v.vram[0x2010], 0xdd);
    vga_free(&v);
}

static void test_retrace_status(void)
{
    vga_dev v = {0};
    vga_reset(&v);
    uint8_t status = 0;
    for (unsigned i = 0; i < 31; ++i) {
        vga_io_read(&v, VGA_STATUS_COLOR, &status);
        CHECK_EQ(status, 9);
    }
    vga_io_read(&v, VGA_STATUS_COLOR, &status);
    CHECK_EQ(status, 0);
    vga_io_read(&v, VGA_STATUS_COLOR, &status);
    CHECK_EQ(status, 1);
    vga_io_read(&v, VGA_STATUS_MONO, &status);
    CHECK_EQ(status, 0xff);
    vga_io_read(&v, VGA_STATUS_COLOR, &status);
    CHECK_EQ(status, 0);
}

static void write_sr(vga_dev *v, uint8_t index, uint8_t value)
{
    vga_io_write(v, VGA_SEQ_INDEX, index);
    vga_io_write(v, VGA_SEQ_DATA, value);
}

static void write_cr(vga_dev *v, uint8_t index, uint8_t value)
{
    vga_io_write(v, VGA_CRTC_INDEX2, index);
    vga_io_write(v, VGA_CRTC_DATA2, value);
}

static void test_programmed_retrace(void)
{
    static const struct {
        uint8_t horizontal_total, horizontal_blank, horizontal_end;
        uint8_t total, overflow, blank, blank_end, sync, sync_end, numerator;
        unsigned clocks_per_line, clocks_per_character;
        unsigned vertical_blank, vertical_sync, vertical_sync_end, last_line;
    } modes[] = {
        /* 800 dots x 525 lines, then 1056 dots x 628 lines. */
        {95, 80, 36, 11, 0x2c, 224, 12, 234, 12, 60,
         400, 4, 480, 490, 492, 524},
        {127, 100, 4, 114, 0xa0, 88, 115, 89, 13, 120,
         264, 2, 600, 601, 605, 627},
    };
    for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; ++i) {
        vga_dev v = {0};
        vga_reset(&v);
        /* SR1 chooses eight dots, and the documented PLL derives either
         * 2 or 4 dot clocks per reference clock in these synthetic modes. */
        write_sr(&v, 0x01, 1);
        write_sr(&v, 0x0b, modes[i].numerator);
        write_sr(&v, 0x1b, 60);
        write_cr(&v, 0x00, modes[i].horizontal_total);
        write_cr(&v, 0x02, modes[i].horizontal_blank);
        write_cr(&v, 0x03, modes[i].horizontal_end & 31u);
        write_cr(&v, 0x05, modes[i].horizontal_end & 32u ? 128 : 0);
        write_cr(&v, 0x06, modes[i].total);
        write_cr(&v, 0x07, modes[i].overflow);
        write_cr(&v, 0x09, i ? 0x20 : 0);
        write_cr(&v, 0x10, modes[i].sync);
        write_cr(&v, 0x11, modes[i].sync_end);
        write_cr(&v, 0x15, modes[i].blank);
        write_cr(&v, 0x16, modes[i].blank_end);
        write_cr(&v, 0x17, 0x80);
        const unsigned line = modes[i].clocks_per_line;
        const unsigned horizontal_start = modes[i].horizontal_blank * modes[i].clocks_per_character;
        const unsigned samples[][2] = {
            {0, 0}, {horizontal_start - 1, 0}, {horizontal_start, 1}, {line, 0},
            {modes[i].vertical_blank * line, 1}, {modes[i].vertical_sync * line, 9},
            {modes[i].vertical_sync_end * line - 1, 9}, {modes[i].vertical_sync_end * line, 1},
            {modes[i].last_line * line, 0}, {(modes[i].last_line + 1) * line, 0},
            {(modes[i].last_line + 1 + modes[i].vertical_sync) * line, 9},
        };
        unsigned previous = 0;
        for (unsigned j = 0; j < sizeof samples / sizeof samples[0]; ++j) {
            vga_retrace_tick(&v, samples[j][0] - previous, 14318180);
            previous = samples[j][0];
            uint8_t status = 0;
            for (unsigned read = 0; read < 36; ++read) {
                CHECK_EQ(vga_io_read(&v, VGA_STATUS_COLOR, &status), 1);
                CHECK_EQ(status & 9, samples[j][1]);
            }
        }
    }
}

int main(void)
{
    test_claims();
    test_sr6_special();
    test_cr_skipped_indices();
    test_reset_baseline();
    test_register_independence();
    test_index_data_pairs();
    test_status_ports();
    test_dac();

    test_vram_enable();
    test_vram_apertures();
    test_dump();
    test_foreign_ports();
    test_scanout();
    test_blt_color_expand();
    test_blt_patterns();
    test_blt_host_upload();
    test_blt_linear_copy();
    test_linear_color_expand();
    test_retrace_status();
    test_programmed_retrace();

    if (failures) {
        fprintf(stderr, "test_vga: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_vga: all %d checks passed\n", checks);
    return 0;
}
