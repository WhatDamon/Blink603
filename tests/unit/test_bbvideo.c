/* Exercise the guest-visible bbvideo register and command interface. */
#include "core/bbvideo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        long long g_ = (long long)(got);                                     \
        long long w_ = (long long)(want);                                    \
        if (g_ != w_) {                                                      \
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",             \
                    __FILE__, __LINE__, g_, w_);                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

/* The index is followed by four little-endian register bytes. */
static void put_reg(bbvideo_dev *b, int reg, uint32_t v)
{
    bbvideo_io_write(b, BBVIDEO_IO_BASE, (uint8_t)reg);
    for (int i = 0; i < 4; i++)
        bbvideo_io_write(b, BBVIDEO_IO_BASE + 1 + i, (uint8_t)(v >> (8 * i)));
}

static uint32_t get_reg(bbvideo_dev *b, int reg)
{
    bbvideo_io_write(b, BBVIDEO_IO_BASE, (uint8_t)reg);

    uint32_t v = 0;
    uint8_t  x;
    for (int i = 0; i < 4; i++) {
        bbvideo_io_read(b, BBVIDEO_IO_BASE + 1 + i, &x);
        v |= (uint32_t)x << (8 * i);
    }
    return v;
}

/*
 * Write eleven big-endian words to the final VRAM page, then trigger the command at
 * I/O port 0xbb5.
 */
static void command(bbvideo_dev *b, uint32_t cmd, const int32_t arg[10])
{
    uint8_t *page = b->vram + BBVIDEO_CMD_OFFSET;

    uint32_t w[BBVIDEO_CMD_WORDS];
    w[0] = cmd;
    for (int i = 0; i < 10; i++) w[1 + i] = (uint32_t)arg[i];

    for (int i = 0; i < BBVIDEO_CMD_WORDS; i++) {
        page[i * 4 + 0] = (uint8_t)(w[i] >> 24);
        page[i * 4 + 1] = (uint8_t)(w[i] >> 16);
        page[i * 4 + 2] = (uint8_t)(w[i] >> 8);
        page[i * 4 + 3] = (uint8_t)w[i];
    }
    bbvideo_io_write(b, BBVIDEO_IO_BASE + 5, 0);
}

static int setup(bbvideo_dev *b)
{
    memset(b, 0, sizeof(*b));
    b->present = 1;
    bbvideo_reset(b);
    if (bbvideo_alloc_vram(b) != 0) return -1;

    put_reg(b, BBV_REG_WIDTH, 640);
    put_reg(b, BBV_REG_HEIGHT, 480);
    put_reg(b, BBV_REG_DEPTH, 32);
    put_reg(b, BBV_REG_PITCH, 640 * 4);
    put_reg(b, BBV_REG_ENABLE, 1);
    return 0;
}

/* ------------------------------------------------------------------ */

static void test_identity(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    /* The guest driver checks for 'BBV1' when probing for the card. */
    CHECK_EQ(get_reg(&b, BBV_REG_ID), 0x42425631u);
    CHECK_EQ(get_reg(&b, BBV_REG_VRAM), BBVIDEO_VRAM_SIZE);
    CHECK_EQ(get_reg(&b, BBV_REG_CAPS), BBV_CAP_2D | BBV_CAP_CURSOR);

    bbvideo_free(&b);
}

static void test_mode(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    bbvideo_mode m;
    CHECK_EQ(bbvideo_mode_of(&b, &m), 0);
    CHECK_EQ(m.width, 640);
    CHECK_EQ(m.height, 480);
    CHECK_EQ(m.depth, 32);
    CHECK_EQ(m.pitch, 2560);

    put_reg(&b, BBV_REG_WIDTH, 2);
    put_reg(&b, BBV_REG_HEIGHT, 1);
    put_reg(&b, BBV_REG_START, BBVIDEO_CMD_OFFSET - 8);
    CHECK_EQ(bbvideo_mode_of(&b, &m), 0);

    const int32_t fill[10] = {0, 0, 1, 0, 0x56341200, 0, 0, 0, 0, 0};
    put_reg(&b, BBV_REG_START, BBVIDEO_CMD_OFFSET - 4);
    CHECK(bbvideo_mode_of(&b, &m) != 0);
    command(&b, BBV_CMD_FILL, fill);
    CHECK_EQ(b.vram[BBVIDEO_CMD_OFFSET - 4], 0);
    CHECK_EQ(b.vram[BBVIDEO_CMD_OFFSET], 0);

    /* Disabling the adapter leaves no active mode. */
    put_reg(&b, BBV_REG_ENABLE, 0);
    CHECK(bbvideo_mode_of(&b, &m) != 0);

    bbvideo_free(&b);
}

static void test_fill(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    bbvideo_mode m;
    bbvideo_mode_of(&b, &m);

    /*
     * Fill (10,20) through (19,29) with red. The 32-bit framebuffer stores pixels
     * as BGRX bytes.
     */
    int32_t a[10] = { 10, 20, 19, 29, 0x0000ff00, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_FILL, a);

    uint8_t *p = b.vram + m.pitch * 20 + 4 * 10;
    CHECK_EQ(p[0], 0x00);   /* B */
    CHECK_EQ(p[1], 0x00);   /* G */
    CHECK_EQ(p[2], 0xff);   /* R */

    uint8_t *q = b.vram + m.pitch * 20 + 4 * 30;
    CHECK_EQ(q[2], 0x00);

    CHECK_EQ(b.stat_fill, 1u);
    bbvideo_free(&b);
}

static void test_clip(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    /* A fully clipped command increments the command count without touching pixels. */
    int32_t a[10] = { -100, -100, -50, -50, 0xffffffff, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_FILL, a);
    CHECK_EQ(b.stat_fill, 1u);

    int32_t a2[10] = { -10, -10, 5, 5, 0xffffff00, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_FILL, a2);
    CHECK_EQ(b.stat_fill, 2u);

    uint8_t *p = b.vram;
    CHECK_EQ(p[0], 0xff);

    bbvideo_free(&b);
}

static void test_invert(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    bbvideo_mode m;
    bbvideo_mode_of(&b, &m);

    int32_t fill[10] = { 10, 20, 19, 29, 0x0000ff00, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_FILL, fill);

    int32_t inv[10] = { 10, 20, 19, 29, 0, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_INVERT, inv);

    uint8_t *p = b.vram + m.pitch * 20 + 4 * 10;
    CHECK_EQ(p[0], 0xff);
    CHECK_EQ(p[1], 0xff);
    CHECK_EQ(p[2], 0x00);

    CHECK_EQ(b.stat_invert, 1u);
    bbvideo_free(&b);
}

static void test_line(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    bbvideo_mode m;
    bbvideo_mode_of(&b, &m);

    int32_t a[10] = { 0, 0, 9, 9, 0x00ff0000, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_LINE, a);

    uint8_t *p0 = b.vram + m.pitch * 0 + 4 * 0;
    uint8_t *p5 = b.vram + m.pitch * 5 + 4 * 5;
    uint8_t *p9 = b.vram + m.pitch * 9 + 4 * 9;

    CHECK_EQ(p0[1], 0xff);
    CHECK_EQ(p5[1], 0xff);   /* Bresenham must visit the midpoint. */
    CHECK_EQ(p9[1], 0xff);

    CHECK_EQ(b.stat_line, 1u);
    bbvideo_free(&b);
}

static void test_blit(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    bbvideo_mode m;
    bbvideo_mode_of(&b, &m);

    int32_t fill[10] = { 10, 20, 10, 20, 0x0000ff00, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_FILL, fill);

    int32_t blit[10] = { 10, 20, 100, 200, 0, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_BLIT, blit);

    uint8_t *src = b.vram + m.pitch * 20 + 4 * 10;
    uint8_t *dst = b.vram + m.pitch * 200 + 4 * 100;

    CHECK_EQ(dst[2], src[2]);
    CHECK_EQ(dst[0], src[0]);

    CHECK_EQ(b.stat_blit, 1u);
    bbvideo_free(&b);
}

static void test_blit_overlaps_and_clipping(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    /* Recorded Tracker blits and boundary cases. The last offsets are inclusive. */
    static const int32_t blits[][10] = {
        {97, 62, 106, 71, 340, 240},
        {964, 183, 934, 153, 59, 259},
        {526, 765, 526, 767, 340, 0},
        {1023, 11, 1023, 10, 0, 1},
        {1022, 767, 1023, 767, 0, 0},
        {10, 10, 20, 20, -1, 1},
        {10, 10, 20, 20, 1, -1},
        {106, 71, 97, 62, 340, 240},
        {97, 62, 106, 62, 340, 240},
        {106, 62, 97, 62, 340, 240},
        {20, 210, 12, 213, 50, 30},
        {-3, -2, 0, 1, 14, 12},
        {3, 2, -3, -2, 14, 12},
        {1018, 755, 1010, 760, 24, 24},
        {1010, 760, 1018, 755, 24, 24},
        {1024, 10, 10, 20, 10, 5},
        {10, 20, 10, INT32_MIN, 5, 5},
    };
    put_reg(&b, BBV_REG_WIDTH, 1024);
    put_reg(&b, BBV_REG_HEIGHT, 768);
    put_reg(&b, BBV_REG_START, 4096);
    bbvideo_mode m;
    if (bbvideo_mode_of(&b, &m) != 0) { CHECK(0); bbvideo_free(&b); return; }

    uint32_t *pixels = (uint32_t *)(b.vram + m.start);
    const size_t count = (size_t)m.width * m.height;
    uint32_t *expected = malloc(count * sizeof *expected);
    CHECK(expected != NULL);
    if (!expected) { bbvideo_free(&b); return; }
    for (size_t i = 0; i < sizeof blits / sizeof blits[0]; ++i) {
        for (size_t j = 0; j < count; ++j)
            pixels[j] = expected[j] = (uint32_t)j + 1;

        const int32_t *args = blits[i];
        for (int row = 0; row <= args[5]; ++row) {
            const int64_t sy = (int64_t)args[1] + row, dy = (int64_t)args[3] + row;
            if (sy < 0 || sy >= m.height || dy < 0 || dy >= m.height) continue;
            for (int col = 0; col <= args[4]; ++col) {
                const int64_t sx = (int64_t)args[0] + col, dx = (int64_t)args[2] + col;
                if (sx < 0 || sx >= m.width || dx < 0 || dx >= m.width) continue;
                expected[dy * m.width + dx] = pixels[sy * m.width + sx];
            }
        }
        command(&b, BBV_CMD_BLIT, args);
        if (memcmp(pixels, expected, count * sizeof *expected) != 0) {
            fprintf(stderr, "FAIL blit (%d,%d) to (%d,%d), %dx%d\n",
                    args[0], args[1], args[2], args[3], args[4], args[5]);
            failures++;
        }
    }
    free(expected);
    bbvideo_free(&b);
}

static void test_cursor(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    int32_t shape[10] = { 16, 16, 0, 0, 0, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_CURSOR_SHAPE, shape);
    CHECK_EQ(b.cursor_w, 16);
    CHECK_EQ(b.cursor_h, 16);

    int32_t show[10] = { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_CURSOR_SHOW, show);
    CHECK_EQ(b.cursor_on, 1);

    /* Invalid sizes leave the last accepted cursor shape in place. */
    int32_t big[10] = { 65, 65, 0, 0, 0, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_CURSOR_SHAPE, big);
    CHECK_EQ(b.cursor_w, 16);
    CHECK_EQ(b.cursor_h, 16);

    bbvideo_free(&b);
}

static void test_ports(void)
{
    /* The guest uses the ISA window at 0xbb0-0xbbf. */
    CHECK(bbvideo_claims(0xbb0));
    CHECK(bbvideo_claims(0xbbf));
    CHECK(!bbvideo_claims(0xbaf));
    CHECK(!bbvideo_claims(0xbc0));
}

static void test_render(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }

    bbvideo_mode m;
    bbvideo_mode_of(&b, &m);

    int32_t fill[10] = { 0, 0, 639, 0, 0x56341200, 0, 0, 0, 0, 0 };
    command(&b, BBV_CMD_FILL, fill);

    uint32_t *argb = (uint32_t *)malloc((size_t)m.width * m.height * 4);
    CHECK(argb != NULL);
    if (argb) {
        CHECK_EQ(bbvideo_render(&b, &m, argb), 0);
        /* 0x56341200 -> BGRX 56 34 12 -> 0xFF123456 */
        CHECK_EQ(argb[0], 0xff123456u);
        CHECK_EQ(argb[m.width], 0xff000000u);
        free(argb);
    }

    bbvideo_free(&b);
}

static void test_mode_switch_colors(void)
{
    bbvideo_dev b;
    if (setup(&b) != 0) { CHECK(0); return; }
    static const struct {
        unsigned width, height, depth;
        uint32_t fill, expected;
    } modes[] = {
        {800, 600, 8, 0xaa, 0xff18b040u},
        {1024, 768, 15, 0xc87eu, 0xffffb542u},
        {1152, 900, 16, 0x88fdu, 0xffffb242u},
        {1600, 1200, 32, 0x40b0ff00u, 0xffffb040u},
        {960, 540, 32, 0x40b0ff00u, 0xffffb040u},
    };
    uint32_t *argb = malloc(1600u * 1200u * sizeof(*argb));
    CHECK(argb != NULL);
    put_reg(&b, BBV_REG_PAL_INDEX, 0xaa);
    put_reg(&b, BBV_REG_PAL_DATA, 0x18b040);
    for (unsigned i = 0; argb && i < sizeof modes / sizeof modes[0]; i++) {
        put_reg(&b, BBV_REG_WIDTH, modes[i].width);
        put_reg(&b, BBV_REG_HEIGHT, modes[i].height);
        put_reg(&b, BBV_REG_DEPTH, modes[i].depth);
        bbvideo_mode m;
        if (bbvideo_mode_of(&b, &m) != 0) { CHECK(0); continue; }
        CHECK_EQ(m.width, modes[i].width);
        CHECK_EQ(m.height, modes[i].height);
        CHECK_EQ(m.depth, modes[i].depth);
        CHECK_EQ(m.pitch, modes[i].width * ((modes[i].depth + 7) / 8));
        const int32_t fill[10] = {(int32_t)m.width - 1, (int32_t)m.height - 1,
                                  (int32_t)m.width - 1, (int32_t)m.height - 1,
                                  (int32_t)modes[i].fill, 0, 0, 0, 0, 0};
        command(&b, BBV_CMD_FILL, fill);
        CHECK_EQ(bbvideo_render(&b, &m, argb), 0);
        CHECK_EQ(argb[(size_t)m.width * m.height - 1], modes[i].expected);
    }
    free(argb);
    bbvideo_free(&b);
}

int main(void)
{
    test_identity();
    test_mode();
    test_fill();
    test_clip();
    test_invert();
    test_line();
    test_blit();
    test_blit_overlaps_and_clipping();
    test_cursor();
    test_ports();
    test_render();
    test_mode_switch_colors();

    if (failures) {
        fprintf(stderr, "test_bbvideo: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_bbvideo: all checks passed\n");
    return 0;
}
