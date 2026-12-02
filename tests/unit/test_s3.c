#include "core/s3.h"

#include <stdio.h>
#include <stdlib.h>

static s3_dev s;
static vga_dev v;
static unsigned failures;

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        failures++; \
    } \
} while (0)

static void out(uint16_t port, uint8_t value)
{
    CHECK(s3_io_write(&s, &v, port, value) == 1);
}

static uint8_t in(uint16_t port)
{
    uint8_t value = 0;
    CHECK(s3_io_read(&s, &v, port, &value) == 1);
    return value;
}

static void outw(uint16_t port, uint16_t value)
{
    out(port, (uint8_t)value);
    out((uint16_t)(port + 1), (uint8_t)(value >> 8));
}

static void crtc(uint8_t reg, uint8_t value)
{
    out(VGA_CRTC_INDEX2, reg);
    out(VGA_CRTC_DATA2, value);
}

static uint8_t read_crtc(uint8_t reg)
{
    out(VGA_CRTC_INDEX2, reg);
    return in(VGA_CRTC_DATA2);
}

static void reset(void)
{
    vga_reset(&v);
    s3_reset(&s);
}

static void unlock(void)
{
    crtc(0x38, 0x48);
    crtc(0x39, 0xa5);
}

static uint8_t mem(uint32_t addr, int linear)
{
    uint8_t value = 0;
    CHECK(s3_vram_read(&s, &v, addr, linear, &value) == 1);
    return value;
}

static void put(uint32_t addr, int linear, uint8_t value)
{
    CHECK(s3_vram_write(&s, &v, addr, linear, value) == 1);
}

static void test_registers(void)
{
    reset();
    CHECK(read_crtc(0x2d) == 0x88);
    CHECK(read_crtc(0x2e) == 0xc0);
    CHECK(read_crtc(0x30) == 0xc0);
    CHECK(read_crtc(0x36) == 0x0e);
    crtc(0x31, 0xff);
    crtc(0x58, 0xff);
    CHECK(read_crtc(0x31) == 0);
    CHECK(read_crtc(0x58) == 0);
    unlock();
    crtc(0x30, 0xff);
    crtc(0x31, 0x09);
    crtc(0x58, 0x13);
    CHECK(read_crtc(0x30) == 0xc0);
    CHECK(read_crtc(0x31) == 0x09);
    CHECK(read_crtc(0x58) == 0x13);
    v.bar0 = 0x12800000;
    CHECK(read_crtc(0x59) == 0x12);
    CHECK(read_crtc(0x5a) == 0x80);
    crtc(0x59, 0x24);
    CHECK(v.bar0 == 0x24800000);

    crtc(0x01, 17);
    crtc(0x11, 0x80);
    crtc(0x01, 49);
    CHECK(read_crtc(0x01) == 17);
    out(VGA_MISC_OUT, 0);
    CHECK(in(VGA_CRTC_INDEX2) == 0xff);
    out(VGA_CRTC_INDEX, 0x30);
    CHECK(in(VGA_CRTC_DATA) == 0xc0);

    out(VGA_DAC_MASK, 0x7f);
    for (unsigned i = 0; i < 4; ++i) CHECK(in(VGA_DAC_MASK) == 0x7f);
    CHECK(in(VGA_DAC_MASK) == 0);
    CHECK(in(VGA_DAC_MASK) == 0x84);
    CHECK(in(VGA_DAC_MASK) == 0x98);
    for (unsigned i = 0; i < 4; ++i) CHECK(in(VGA_DAC_MASK) == 0x7f);
    out(VGA_DAC_MASK, 0x32);
    for (unsigned i = 0; i < 4; ++i) CHECK(in(VGA_DAC_MASK) == 0x7f);
    CHECK(in(VGA_DAC_MASK) == 0x32);
    CHECK(s3_io_write(&s, &v, 0x60, 0) == 0);
}

static void test_memory(void)
{
    reset();
    unlock();
    crtc(0x31, 0x09);
    crtc(0x35, 2);
    crtc(0x51, 4);
    crtc(0x58, 0x13);
    put(0x20, 0, 0xa5);
    CHECK(mem(0x120020, 1) == 0xa5);
    crtc(0x6a, 0x52);
    CHECK(mem(0x20, 0) == 0xa5);
    put(0x520020, 1, 0xd6);
    CHECK(mem(0x20, 0) == 0xd6);
    CHECK(mem(0x10000, 0) == 0xff);
    crtc(0x58, 0x10);
    CHECK(mem(0x20, 1) == 0xff);
    CHECK(s3_vram_write(&s, &v, S3_BAR_SIZE, 1, 0) == 0);

    /* Standard planar writes, read mode 1 and latch copy. */
    crtc(0x31, 0);
    out(VGA_SEQ_INDEX, 2);
    out(VGA_SEQ_DATA, 5);
    out(VGA_GFX_INDEX, 8);
    out(VGA_GFX_DATA, 0xff);
    put(0, 0, 0x95);
    CHECK(v.vram[0] == 0x95 && v.vram[1] == 0 && v.vram[2] == 0x95);
    out(VGA_GFX_INDEX, 2);
    out(VGA_GFX_DATA, 5);
    out(VGA_GFX_INDEX, 7);
    out(VGA_GFX_DATA, 0x0f);
    out(VGA_GFX_INDEX, 5);
    out(VGA_GFX_DATA, 9);
    CHECK(mem(0, 0) == 0x95);
    put(1, 0, 0);
    CHECK(v.vram[4] == 0x95 && v.vram[6] == 0x95);
}

static void test_scanout(void)
{
    vga_mode mode;
    uint32_t pixels[32];
    reset();
    unlock();
    crtc(0x3a, 0x10);
    crtc(0x13, 1);
    crtc(0x0d, 1);
    out(VGA_DAC_WRITE, 6);
    out(VGA_DAC_DATA, 0x11);
    out(VGA_DAC_DATA, 0x22);
    out(VGA_DAC_DATA, 0x33);
    out(VGA_DAC_MASK, 0x0f);
    v.vram[4] = 0xf6;
    CHECK(s3_mode_of(&s, &v, &mode) == 0);
    CHECK(mode.width == 8 && mode.height == 1 && mode.stride == 8);
    CHECK(mode.bpp == 8 && mode.start == 4);
    CHECK(s3_render(&s, &v, &mode, pixels) == 0);
    CHECK(pixels[0] == 0xff458acf);

    crtc(0x55, 1);
    out(VGA_DAC_MASK, 0x30);
    v.vram[4] = 0xe0;
    v.vram[5] = 0x07;
    CHECK(s3_mode_of(&s, &v, &mode) == 0);
    CHECK(mode.width == 4 && mode.bpp == 16);
    CHECK(s3_render(&s, &v, &mode, pixels) == 0);
    CHECK(pixels[0] == 0xff00ff00);

    out(VGA_DAC_MASK, 0x10);
    v.vram[4] = 0x00;
    v.vram[5] = 0x7c;
    CHECK(s3_mode_of(&s, &v, &mode) == 0 && mode.bpp == 15);
    CHECK(s3_render(&s, &v, &mode, pixels) == 0);
    CHECK(pixels[0] == 0xffff0000);

    out(VGA_DAC_MASK, 0x50);
    crtc(1, 3);
    crtc(0x51, 0x10);
    crtc(0x69, 1);
    v.vram[0x40004] = 0x56;
    v.vram[0x40005] = 0x34;
    v.vram[0x40006] = 0x12;
    CHECK(s3_mode_of(&s, &v, &mode) == 0);
    CHECK(mode.width == 8 && mode.bpp == 32);
    CHECK(mode.stride == 0x808 && mode.start == 0x40004);
    CHECK(s3_render(&s, &v, &mode, pixels) == 0);
    CHECK(pixels[0] == 0xff123456);

    mode.start = v.vram_size - 1;
    v.vram[mode.start] = 0xab;
    v.vram[0] = 0xcd;
    v.vram[1] = 0xef;
    CHECK(s3_render(&s, &v, &mode, pixels) == 0);
    CHECK(pixels[0] == 0xffefcdab);
}

static void test_engine(void)
{
    reset();
    unlock();
    CHECK(in(0x9ae9) == 0xff);
    crtc(0x40, 1);
    crtc(0x50, 0x40);
    CHECK(in(0x9ae8) == 0 && in(0x9ae9) == 4);
    outw(0xa6e8, 0x007f);
    outw(0x86e8, 2);
    outw(0x82e8, 1);
    outw(0x96e8, 2);
    outw(0xbee8, 1);
    outw(0xbee8, 0x2003);
    outw(0x9ae8, 0x40b0);
    CHECK(v.vram[642] == 0 && v.vram[643] == 0x7f && v.vram[644] == 0x7f);
    CHECK(v.vram[1283] == 0x7f && v.vram[1285] == 0);
    CHECK(in(0x82e8) == 3);

    outw(0xbae8, 0x67);
    outw(0x86e8, 3);
    outw(0x82e8, 1);
    outw(0x8ee8, 10);
    outw(0x8ae8, 1);
    outw(0x96e8, 1);
    outw(0xbee8, 0);
    outw(0x9ae8, 0xc0b0);
    CHECK(v.vram[650] == 0x7f && v.vram[651] == 0x7f);

    crtc(0x53, 0x10);
    put(0xbae8, 0, 0x47);
    put(0xbae9, 0, 0);
    outw(0x86e8, 4);
    outw(0x82e8, 0);
    outw(0x9ae8, 0x53b0);
    put(0, 0, 0x12);
    put(1, 0, 0x34);
    CHECK(v.vram[4] == 0x12 && v.vram[5] == 0x34);

    /* A low-byte-only write must leave the active command intact. */
    outw(0x86e8, 4);
    outw(0x82e8, 0);
    outw(0x9ae8, 0x53b0);
    out(0x9ae8, 0);
    put(0, 0, 0x56);
    put(1, 0, 0x78);
    CHECK(v.vram[4] == 0x56 && v.vram[5] == 0x78);

    /* Changing pixel depth during an upload must not overrun the byte latch. */
    crtc(0x50, 0x70);
    outw(0x86e8, 4);
    outw(0x82e8, 0);
    outw(0x9ae8, 0x51b0);
    put(0, 0, 0x9a);
    put(1, 0, 0xbc);
    put(2, 0, 0xde);
    crtc(0x50, 0x40);
    put(3, 0, 0x12);
    put(4, 0, 0x34);
    CHECK(v.vram[4] == 0x9a && v.vram[5] == 0x34);
}

/* Display and drawing register values from the DR6 reference boot. */
static void test_dr6_mode(void)
{
    vga_mode mode;
    reset();
    unlock();
    crtc(0x31, 0x8c);
    crtc(0x3a, 0x95);
    crtc(0x40, 0xd1);
    crtc(0x50, 0x40);
    crtc(0x58, 0x11);
    crtc(0x01, 0x4f);
    crtc(0x07, 0x3e);
    crtc(0x09, 0x40);
    crtc(0x12, 0xdf);
    crtc(0x13, 0x50);
    outw(0x4ae8, 0x0011);
    CHECK(s3_mode_of(&s, &v, &mode) == 0);
    CHECK(mode.width == 640 && mode.height == 480 && mode.bpp == 8);
    CHECK(mode.stride == 640 && mode.start == 0);

    outw(0xaae8, 0xffff);
    outw(0xa6e8, 0x00d3);
    outw(0x96e8, 639);
    outw(0xbee8, 479);
    outw(0x9ae8, 0x40b3);
    CHECK(mem(0, 1) == 0xd3 && mem(640 * 480 - 1, 1) == 0xd3);
    CHECK(mem(640 * 480, 1) == 0);

    outw(0xa6e8, 0x0012);
    outw(0x86e8, 176);
    outw(0x82e8, 50);
    outw(0x96e8, 85);
    outw(0x8ee8, 0xff54);
    outw(0x8ae8, 0);
    outw(0x92e8, 0xffa9);
    outw(0x9ae8, 0x24d3);
    CHECK(mem(49 * 640 + 176, 1) == 0xd3);
    CHECK(mem(50 * 640 + 176, 1) == 0x12 && mem(135 * 640 + 176, 1) == 0x12);
    CHECK(mem(135 * 640 + 177, 1) == 0xd3);
}

int main(void)
{
    if (vga_alloc_vram(&v) != 0) return EXIT_FAILURE;
    test_registers();
    test_memory();
    test_scanout();
    test_engine();
    test_dr6_mode();
    vga_free(&v);
    if (failures) fprintf(stderr, "S3: %u checks failed\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
