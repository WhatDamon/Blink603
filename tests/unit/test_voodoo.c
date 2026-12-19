#include "core/voodoo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    TRIANGLE = 0x080, COLOR_PATH = 0x104, FOG_MODE = 0x108, ALPHA_MODE = 0x10c,
    FBZ_MODE = 0x110, FOG_COLOR = 0x12c,
    CLIP_X = 0x118, CLIP_Y = 0x11c, COUNTER_RESET = 0x120, FAST_FILL = 0x124,
    SWAP = 0x128, CHROMA_KEY = 0x134, COLOR1 = 0x148,
    CHROMA_FAILURES = 0x150, DEPTH_FAILURES = 0x154,
    VIDEO_DIMENSIONS = 0x20c, FBI_INIT0 = 0x210, FBI_INIT1 = 0x214,
    FBI_INIT2 = 0x218, TMU_MODE = 0x300, TMU_LOD = 0x304, TMU_BASE = 0x30c,
    LFB_MODE = 0x114, ZA_COLOR = 0x130, PIXELS_OUT = 0x15c, ALPHA_FAILURES = 0x158,
    LFB = 0x400000, TEXTURE = 0x800000, PIPELINE = 1 << 8,
    ALPHA_PLANES = 1 << 18, ALPHA_MASK = 1 << 13,
    CLIP = 1, CHROMA_TEST = 1 << 1, DEPTH_TEST = 1 << 4, DEPTH_LESS = 1 << 5,
    COLOR_WRITE = 1 << 9, AUX_WRITE = 1 << 10, DRAW_BACK = 1 << 14,
    TEXTURE_SOURCE = (1 << 27) | 1, LOCAL_RGB = (1 << 12) | (1 << 18),
    CLOCK_HZ = 60 * 100,
    INIT_WRITE = 1, PCI_FIFO = 2
};

static int failures;

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); ++failures; } \
} while (0)

/* Registers are little-endian while the PowerPC supplies big-endian values. */
static uint32_t bus_order(uint32_t word)
{
    return (word << 24) | ((word << 8) & 0xff0000) |
           ((word >> 8) & 0xff00) | (word >> 24);
}

static void put(voodoo_state *v, unsigned reg, uint32_t value, unsigned tmu_count)
{
    voodoo_write(v, reg, 4, bus_order(value), INIT_WRITE | PCI_FIFO, tmu_count);
}

static uint32_t get(const voodoo_state *v, unsigned reg)
{
    return bus_order(voodoo_read(v, reg, 4, 1));
}

static void advance_frame(voodoo_state *v)
{
    voodoo_tick(v, CLOCK_HZ / 60, CLOCK_HZ, INIT_WRITE | PCI_FIFO, 2);
}

static void count_swap(void *user)
{
    unsigned *swaps = user;
    ++*swaps;
}

static void test_swap_notifications(voodoo_state *v)
{
    unsigned swaps = 0;
    v->buffer_swapped = count_swap;
    v->buffer_swapped_user = &swaps;
    voodoo_reset(v);
    put(v, SWAP, 0, 2);
    put(v, SWAP, 0, 2);
    CHECK(swaps == 2);
    put(v, SWAP, 1, 2);
    put(v, SWAP, 0, 2);
    CHECK(swaps == 2);
    advance_frame(v);
    CHECK(swaps == 4);
    v->buffer_swapped = NULL;
    v->buffer_swapped_user = NULL;
}

static void test_upload(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, TMU_BASE, 8, 2);
    put(v, TEXTURE, 0x04030201, 2);
    CHECK(memcmp(v->texture_ram[0] + 64, "\1\2\3\4", 4) == 0);
    CHECK(v->texture_ram[1][64] == 0);

    /* Level 1 follows the 256x256 level 0 in an 8-bit texture. */
    put(v, TEXTURE + (1 << 17), 0x08070605, 2);
    CHECK(memcmp(v->texture_ram[0] + 64 + 256 * 256, "\5\6\7\10", 4) == 0);

    put(v, TMU_LOD, 0x02000000, 2); /* Byte swap on upload. */
    put(v, TEXTURE + (1 << 21), 0x11223344, 1);
    CHECK(v->texture_ram[1][64] == 0);
    put(v, TEXTURE + (1 << 21), 0x11223344, 2);
    CHECK(memcmp(v->texture_ram[1] + 64, "\x11\x22\x33\x44", 4) == 0);
}

static void test_scanout_and_fifo(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, VIDEO_DIMENSIONS, (2 << 16) | 3, 2);
    unsigned width, height;
    CHECK(voodoo_display_mode(v, &width, &height) != 0);
    put(v, FBI_INIT0, 1, 2);
    put(v, FBI_INIT1, 0x10, 2); /* One tile per scanline. */
    put(v, FBI_INIT2, 1 << 11, 2);
    CHECK(voodoo_display_mode(v, &width, &height) == 0 && width == 4 && height == 2);
    put(v, LFB, 0x07e0f800, 2);
    uint32_t frame[2][4];
    CHECK(voodoo_render(v, &frame[0][0], 4) == 0);
    CHECK(frame[0][0] == 0xffff0000 && frame[0][1] == 0xff00ff00);
    CHECK(voodoo_render(v, &frame[0][0], 3) != 0);
    put(v, FBI_INIT1, 0x1010, 2); /* Software blanking preserves the display mode. */
    CHECK(voodoo_render(v, &frame[0][0], 4) == 0 && frame[0][0] == 0xff000000);
    put(v, FBI_INIT1, 0x10, 2);

    put(v, CLIP_X, 4, 2);
    put(v, CLIP_Y, 2, 2);
    put(v, FBZ_MODE, COLOR_WRITE | DRAW_BACK, 2);
    put(v, COLOR1, 0x000000ff, 2);
    put(v, FAST_FILL, 0, 2);
    put(v, SWAP, 3, 2); /* Swap at the second retrace. */
    put(v, TMU_BASE, 32, 2);
    put(v, TEXTURE, 0x8b123456, 2);
    CHECK(v->texture_ram[0][256] == 0);

    advance_frame(v);
    CHECK(voodoo_render(v, &frame[0][0], 4) == 0 && frame[0][0] == 0xffff0000);
    CHECK(v->texture_ram[0][256] == 0);
    advance_frame(v);
    CHECK(voodoo_render(v, &frame[0][0], 4) == 0 && frame[1][3] == 0xff0000ff);
    CHECK(memcmp(v->texture_ram[0] + 256, "\x56\x34\x12\x8b", 4) == 0);
}

static void test_register_alias_and_reset(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, FBI_INIT0, 8, 2);
    voodoo_write(v, COLOR1 | 0x100000, 4, 0x11223344, INIT_WRITE, 2);
    CHECK(get(v, COLOR1) == 0x44332211);
    voodoo_write(v, COLOR1 | 0x200000, 4, 0x11223344, INIT_WRITE, 2);
    CHECK(get(v, COLOR1) == 0x11223344);

    put(v, SWAP, 3, 2);
    put(v, COLOR1, 0xaabbccdd, 2);
    put(v, FBI_INIT0, 2 | 4, 2);
    CHECK(get(v, FBI_INIT0) == (2 | 4));
    CHECK((get(v, 0) & 0x70000380) == 0);
    advance_frame(v);
    CHECK(get(v, COLOR1) == 0x11223344);

    put(v, FBI_INIT0, 0, 2);
    put(v, SWAP, 3, 2);
    voodoo_write(v, COLOR1, 4, bus_order(0xdeadbeef), INIT_WRITE, 2);
    CHECK(get(v, COLOR1) == 0xdeadbeef);
}

static void test_programmed_video_clock(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, VIDEO_DIMENSIONS, (480u << 16) | 639, 2);
    put(v, 0x220, (776u << 16) | 64, 2);
    put(v, 0x224, (497u << 16) | 3, 2);
    put(v, 0x208, 17u << 16, 2);
    /* ICS VCLK0, M=42, N=8, P=1, gives a pixel clock near 31.5 MHz. */
    put(v, 0x22c, 0x0650, 2);
    put(v, 0x22c, 0x0400, 2);
    put(v, 0x22c, 0x052a, 2);
    put(v, 0x22c, 0x0528, 2);
    put(v, 0x22c, 0x040e, 2);
    put(v, 0x22c, 0x0520, 2);
    put(v, SWAP, 1, 2);
    voodoo_tick(v, 1, CLOCK_HZ, INIT_WRITE | PCI_FIFO, 2);
    CHECK(v->front_buffer == 0);
    voodoo_tick(v, 75, CLOCK_HZ, INIT_WRITE | PCI_FIFO, 2);
    CHECK(v->front_buffer == 0);
    voodoo_tick(v, 1, CLOCK_HZ, INIT_WRITE | PCI_FIFO, 2);
    CHECK(v->front_buffer == 1);
}

static void test_mipmap_and_raster(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, FBI_INIT1, 0x10, 1);
    put(v, FBI_INIT2, 1 << 11, 1);
    put(v, CLIP_X, 3, 1);
    put(v, CLIP_Y, 3, 1);
    put(v, COLOR_PATH, TEXTURE_SOURCE, 1);
    put(v, TMU_MODE, LOCAL_RGB | (10 << 8), 1); /* 16-bit RGB565 texture. */
    put(v, TMU_BASE, 64, 1);
    put(v, TEXTURE, 0xf800f800, 1);
    put(v, TEXTURE + (1 << 17), 0x07e007e0, 1);

    /* Triangle vertices are in sixteenths of a pixel. */
    put(v, 0x08, 0, 1); put(v, 0x0c, 0, 1);
    put(v, 0x10, 64, 1); put(v, 0x14, 0, 1);
    put(v, 0x18, 0, 1); put(v, 0x1c, 64, 1);
    put(v, FBZ_MODE, CLIP | COLOR_WRITE | AUX_WRITE, 1);
    put(v, 0x2c, 4 << 12, 1); /* Depth 4 at each fragment. */
    put(v, TRIANGLE, 0, 1);
    CHECK(v->framebuffer[0] == 0xf800);
    CHECK(v->framebuffer[2 * 0x800] == 4);
    CHECK(v->framebuffer[3] == 0); /* Outside the clip rectangle. */

    put(v, TMU_LOD, 4 | (4 << 6), 1); /* Force mip level 1. */
    put(v, CHROMA_KEY, 0x00ff00, 1);
    put(v, FBZ_MODE, CLIP | COLOR_WRITE | CHROMA_TEST, 1);
    put(v, TRIANGLE, 0, 1);
    CHECK(get(v, CHROMA_FAILURES) > 0);
    CHECK(v->framebuffer[0] == 0xf800);

    put(v, FBZ_MODE, CLIP | COLOR_WRITE | DEPTH_TEST | DEPTH_LESS, 1);
    put(v, TRIANGLE, 0, 1);
    CHECK(get(v, DEPTH_FAILURES) > 0 && v->framebuffer[0] == 0xf800);
    put(v, 0x2c, 3 << 12, 1);
    put(v, TRIANGLE, 0, 1);
    CHECK(v->framebuffer[0] == 0x07e0);

    put(v, COUNTER_RESET, 1, 1);
    CHECK(get(v, CHROMA_FAILURES) == 0 && get(v, DEPTH_FAILURES) == 0);

    put(v, TMU_BASE + 4, 96, 1);
    put(v, TMU_LOD, (1u << 24) | 4 | (4 << 6), 1);
    put(v, TEXTURE + (1 << 17), 0x001f001f, 1);
    CHECK(memcmp(v->texture_ram[0] + 768 + 256 * 256 * 2, "\x1f\0\x1f\0", 4) == 0);
    put(v, FBZ_MODE, CLIP | COLOR_WRITE, 1);
    put(v, TRIANGLE, 0, 1);
    CHECK(v->framebuffer[0] == 0x001f);
}

static void test_texture_stages(voodoo_state *v)
{
    enum { TMU0 = 0x800, TMU1 = 0x1000, RGB565 = 10 << 8 };
    voodoo_reset(v);
    put(v, COLOR_PATH, TEXTURE_SOURCE, 2);
    put(v, FBZ_MODE, COLOR_WRITE, 2);
    put(v, 0x10, 64, 2);
    put(v, 0x1c, 64, 2);
    put(v, TMU_MODE, LOCAL_RGB | RGB565, 2);
    put(v, TEXTURE, 0x001ff800, 2);
    put(v, TEXTURE + (1 << 21), 0x07e007e0, 2);
    put(v, TRIANGLE, 0, 2);
    CHECK(v->framebuffer[0] == 0xf800);
    put(v, TMU0 | TMU_MODE, RGB565, 2); /* Pass TMU1 through TMU0. */
    put(v, TRIANGLE, 0, 2);
    CHECK(v->framebuffer[0] == 0x07e0);
    put(v, TMU1 | TMU_MODE, LOCAL_RGB | RGB565 | (1 << 20), 2);
    put(v, TRIANGLE, 0, 2);
    CHECK(v->framebuffer[0] == 0xf81f);

    /* S=0.75 selects red, perspective division by W=0.5 selects blue. */
    put(v, TMU0 | 0x34, 3 << 16, 2);
    put(v, TMU0 | 0x3c, 1 << 29, 2);
    put(v, TMU0 | TMU_MODE, LOCAL_RGB | RGB565, 2);
    put(v, TRIANGLE, 0, 2);
    CHECK(v->framebuffer[0] == 0xf800);
    put(v, TMU0 | TMU_MODE, LOCAL_RGB | RGB565 | 1, 2);
    put(v, TRIANGLE, 0, 2);
    CHECK(v->framebuffer[0] == 0x001f);

    /* Select level 1 by slope. Forcing level 2 makes this magnification. */
    put(v, TMU0 | TMU_MODE, LOCAL_RGB | RGB565 | 4, 2);
    put(v, TMU0 | TMU_LOD, 8 << 6, 2);
    put(v, TEXTURE + (1 << 17) + 512 + 4, 0x07e007e0, 2); /* Level 1, (2, 1) */
    put(v, TEXTURE + (2 << 17), 0x001ff800, 2);
    put(v, TMU0 | 0x34, 3 << 18, 2);
    put(v, TMU0 | 0x38, 2 << 18, 2);
    put(v, TMU0 | 0x54, 2 << 18, 2);
    put(v, TRIANGLE, 0, 2);
    CHECK(v->framebuffer[0] == 0x07e0);
    put(v, TMU0 | TMU_LOD, 8 | (8 << 6), 2);
    put(v, TRIANGLE, 0, 2);
    CHECK(v->framebuffer[0] == 0x780f); /* Equal mix of red and blue. */
}

static void test_lfb_formats(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, FBI_INIT2, 1 << 11, 2);
    uint16_t *aux = v->framebuffer + 4096;
    put(v, FBZ_MODE, ALPHA_PLANES, 2);
    for (unsigned format = 4; format <= 5; ++format) {
        put(v, LFB_MODE, format | (1 << 11), 2);
        aux[0] = 0x55;
        put(v, LFB, 0x81ff0000, 2);
        CHECK(v->framebuffer[0] == 0xf800);
        CHECK(aux[0] == (format == 5 ? 0x81 : 0x55));
    }
    put(v, LFB_MODE, 2 | (2 << 9), 2); /* RGBA5551 */
    put(v, LFB, 0x003ef801, 2);
    CHECK(v->framebuffer[0] == 0xf800 && aux[0] == 255);
    CHECK(v->framebuffer[1] == 0x001f && aux[1] == 0);
    put(v, LFB_MODE, 14 | (3 << 9), 2); /* Depth + BGRA5551 */
    put(v, LFB, 0x1234003f, 2);
    CHECK(v->framebuffer[0] == 0xf800 && aux[0] == 255);
    put(v, FBZ_MODE, 0, 2);
    put(v, LFB, 0x1234003f, 2);
    CHECK(aux[0] == 0x1234);
    put(v, LFB_MODE, 1 | (2 << 9), 2);
    put(v, LFB, 0x07c0f800, 2);
    CHECK(get(v, LFB) == 0x07e0f800);
}

static void test_lfb_pipeline(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, FBI_INIT1, 0x10, 2);
    put(v, FBI_INIT2, 1 << 11, 2);
    memset(v->framebuffer, 0, 8192 * sizeof(uint16_t));
    uint16_t *aux = v->framebuffer + 4096;
    put(v, CLIP_X, (1 << 16) | 3, 2);
    put(v, CLIP_Y, (1 << 16) | 2, 2);
    put(v, FBZ_MODE, CLIP | COLOR_WRITE | AUX_WRITE | ALPHA_PLANES, 2);
    put(v, ZA_COLOR, 0x42000000, 2);
    put(v, LFB_MODE, PIPELINE, 2);
    for (unsigned y = 0; y < 3; ++y) {
        put(v, LFB + y * 2048, 0xf800f800, 2);
        put(v, LFB + y * 2048 + 4, 0xf800f800, 2);
    }
    CHECK(v->framebuffer[1] == 0 && v->framebuffer[129] == 0);
    CHECK(v->framebuffer[64] == 0 && v->framebuffer[67] == 0);
    CHECK(v->framebuffer[65] == 0xf800 && v->framebuffer[66] == 0xf800);
    CHECK(aux[64] == 0 && aux[65] == 0x42 && aux[66] == 0x42 && aux[67] == 0);
    CHECK(get(v, PIXELS_OUT) == 2);
    put(v, FBZ_MODE, COLOR_WRITE | AUX_WRITE | ALPHA_MASK, 2);
    put(v, LFB_MODE, PIPELINE | 5, 2);
    put(v, LFB, 0x80ff0000, 2);
    CHECK(v->framebuffer[0] == 0 && get(v, ALPHA_FAILURES) == 1);
    put(v, LFB, 0x81ff0000, 2);
    CHECK(v->framebuffer[0] == 0xf800 && get(v, ALPHA_FAILURES) == 1);
    put(v, COLOR1, 0x0000ff00, 2);
    put(v, ZA_COLOR, 0x01000000, 2);
    put(v, LFB_MODE, PIPELINE | 15, 2);
    put(v, LFB, 0x00120034, 2);
    CHECK(get(v, LFB) == 0x07e007e0);
    CHECK(aux[0] == 0x34 && aux[1] == 0x12);
    voodoo_write(v, LFB + 2, 2, 0x5600, 3, 2);
    CHECK(aux[0] == 0x34 && aux[1] == 0x56);
    put(v, COUNTER_RESET, 1, 2);
    put(v, FAST_FILL, 0, 2);
    CHECK(get(v, PIXELS_OUT) == 2);
    put(v, LFB_MODE, 0, 2);
    put(v, LFB, 0xff00ff00, 2);
    CHECK(get(v, PIXELS_OUT) == 4);
}

static void test_blend_factors(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, FBI_INIT2, 1 << 11, 2);
    put(v, FBZ_MODE, COLOR_WRITE | AUX_WRITE | ALPHA_PLANES, 2);
    put(v, LFB_MODE, 5, 2);
    put(v, LFB, 0x40ffffff, 2);
    put(v, LFB_MODE, PIPELINE | 5, 2);

    /* Keep destination alpha. Multiply white by the unfogged red
     * source even though additive green fog makes the source yellow. */
    put(v, FOG_MODE, 0x21, 2);
    put(v, FOG_COLOR, 0x00ff00, 2);
    put(v, ALPHA_MODE, (4 << 20) | (15 << 12) | 0x10, 2);
    put(v, LFB, 0x80ff0000, 2);
    CHECK(v->framebuffer[0] == 0xf800);
    CHECK(v->framebuffer[4096] == 0x40);

    put(v, FOG_MODE, 0, 2);
    put(v, ALPHA_MODE, (4 << 20) | (4 << 16) | (4 << 8) | 0x10, 2);
    put(v, LFB, 0x800000ff, 2);
    CHECK(v->framebuffer[0] == 0x001f && v->framebuffer[4096] == 0xc0);
    put(v, LFB, 0x800000ff, 2);
    CHECK(v->framebuffer[4096] == 255);
    put(v, ALPHA_MODE, (15 << 8) | 0x10, 2);
    put(v, LFB, 0xffff0000, 2);
    CHECK(v->framebuffer[0] == 0 && v->framebuffer[4096] == 0);
}

static void test_register_dispatch(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, 0x800 | SWAP, 0, 2);
    CHECK(v->front_buffer == 0);
    put(v, 0x800 | 0x20, 4096, 2);
    CHECK(v->plane[0][0] == 0);
    put(v, 0x800 | TMU_BASE, 5, 2);
    CHECK(v->tmu[0][3] == 5 && v->tmu[1][3] == 0);
    put(v, 0x21c, 1, 2);
    put(v, SWAP, 1, 2);
    put(v, 0x800 | SWAP, 1, 2);
    CHECK((get(v, 0) >> 28) == 1);
    put(v, 0x200024, 4096, 2);
    put(v, 0x21c, 0, 2);
    advance_frame(v);
    CHECK(v->plane[1][0] == 4096 && v->plane[0][1] == 0);
    CHECK(v->front_buffer == 1 && (get(v, 0) >> 28) == 0);
}

static void test_swap_timing(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, VIDEO_DIMENSIONS, (480u << 16) | 639, 2);
    put(v, 0x224, (523u << 16) | 258, 2);
    put(v, 0x208, 43u << 16, 2);
    put(v, SWAP, 1, 2);
    voodoo_tick(v, 1, 60000, 3, 2);
    CHECK(v->front_buffer == 0 && (get(v, 0) & 64));
    CHECK(get(v, 0x204) == 43);
    voodoo_tick(v, 614, 60000, 3, 2);
    CHECK(v->front_buffer == 1 && !(get(v, 0) & 64));
    put(v, SWAP, 3, 2);
    voodoo_tick(v, 2000, 60000, 3, 2);
    CHECK(v->front_buffer == 0 && (get(v, 0) >> 28) == 0);
    /* Rendering already used two refresh periods. The next edge is enough. */
    voodoo_tick(v, 2000, 60000, 3, 2);
    put(v, SWAP, 3, 2);
    CHECK(v->front_buffer == 0 && v->retraces_to_swap == 1);
    voodoo_tick(v, 1000, 60000, 3, 2);
    CHECK(v->front_buffer == 1);
    put(v, SWAP, 3, 2);
    CHECK(v->retraces_to_swap == 2);

    voodoo_reset(v);
    put(v, FBI_INIT2, 0x810, 2);
    put(v, FBZ_MODE, COLOR_WRITE | DRAW_BACK, 2);
    put(v, CLIP_X, 2, 2);
    put(v, CLIP_Y, 1, 2);
    put(v, COLOR1, 0xff0000, 2);
    put(v, FAST_FILL, 0, 2);
    put(v, SWAP, 1, 2);
    put(v, COLOR1, 0xff00, 2);
    put(v, FAST_FILL, 0, 2);
    CHECK(v->framebuffer[2048] == 0xf800 && v->framebuffer[4096] == 0x07e0);
    CHECK(v->queue_count == 0 && v->front_buffer == 0);
    put(v, SWAP, 1, 2);
    put(v, COLOR1, 0xff, 2);
    put(v, FAST_FILL, 0, 2);
    CHECK((get(v, 0) >> 28) == 2);
    advance_frame(v);
    CHECK(v->front_buffer == 1 && v->framebuffer[0] == 0x001f);
    advance_frame(v);
    CHECK(v->front_buffer == 2 && get(v, LFB) == 0x07e007e0);
}

static void test_sync_pulse(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, VIDEO_DIMENSIONS, (480u << 16) | 639, 2);
    put(v, 0x224, (523u << 16) | 2, 2);
    put(v, 0x208, 25u << 16, 2);
    put(v, SWAP, 1, 2);
    /* At 31,500 clocks/s one tick spans one scan line. */
    voodoo_tick(v, 497, 31500, 3, 2);
    CHECK(v->front_buffer == 0 && (get(v, 0) & 64));
    CHECK(get(v, 0x204) == 522);
    voodoo_tick(v, 1, 31500, 3, 2);
    CHECK(v->front_buffer == 1 && !(get(v, 0) & 64));
    voodoo_tick(v, 1, 31500, 3, 2);
    CHECK(!(get(v, 0) & 64));
    voodoo_tick(v, 1, 31500, 3, 2);
    CHECK((get(v, 0) & 64) && get(v, 0x204) == 0);
}

static void test_clut(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, VIDEO_DIMENSIONS, (1 << 16) | 1, 2);
    put(v, FBI_INIT0, 1, 2);
    put(v, LFB, 0x0020f800, 2);
    uint32_t pixels[2];
    for (unsigned i = 0; i <= 32; ++i) put(v, 0x228, i << 24, 2);
    CHECK(voodoo_render(v, pixels, 2) == 0);
    CHECK(pixels[0] == 0xff000000 && pixels[1] == 0xff000000);
    put(v, 0x228, 0x20f00000, 2);
    put(v, 0x228, 0x01008000, 2);
    put(v, 0x228, 0x00000011, 2);
    put(v, 0x228, 0x3fffffff, 2);
    CHECK(voodoo_render(v, pixels, 2) == 0);
    CHECK(pixels[0] == 0xffd20011 && pixels[1] == 0xff004011);
    CHECK(get(v, LFB) == 0x0020f800);
    put(v, FBI_INIT1, 0x1a0, 2);
    put(v, 0x228, 0x000000ff, 2);
    put(v, FBI_INIT1, 0xa0, 2);
    CHECK(voodoo_render(v, pixels, 2) == 0 && pixels[0] == 0xffd20011);
    put(v, FBI_INIT1, 0x10a0, 2);
    CHECK(voodoo_render(v, pixels, 2) == 0 && pixels[0] == 0xff000000);
}

static void test_fifo_pressure(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, SWAP, 1, 2);
    for (unsigned i = 0; i < 64; ++i) put(v, COLOR1, i + 1, 2);
    CHECK((get(v, 0) & 63) == 0);
    CHECK(((get(v, 0) >> 12) & 0xffff) == 0xffff);
    CHECK(get(v, COLOR1) == 0);
    CHECK(voodoo_fifo_full(v));
    advance_frame(v);
    CHECK(get(v, COLOR1) == 64);
    put(v, COLOR1, 65, 2);
    advance_frame(v);
    CHECK(get(v, COLOR1) == 65);
    CHECK((get(v, 0) & 63) == 63);

    voodoo_reset(v);
    put(v, FBI_INIT0, 1 << 13, 2);
    put(v, 0x200, (127 << 18) | (16 << 2), 2);
    put(v, SWAP, 1, 2);
    for (unsigned i = 0; i < 128; ++i) put(v, COLOR1, i, 2);
    CHECK(v->queue_count == 128);
    CHECK((get(v, 0) & 63) > 0);
    CHECK(((get(v, 0) >> 12) & 0xffff) < 0xffff);
    for (unsigned i = 128; i < 65536; ++i) put(v, COLOR1, i, 2);
    CHECK(v->queue_count == 65536 && (get(v, 0) & 63) == 0);
    for (unsigned i = 65536; i <= (1u << 20); ++i) {
        if (voodoo_fifo_full(v)) advance_frame(v);
        put(v, COLOR1, i, 2);
    }
    CHECK(v->queue_count <= 65536);
    advance_frame(v);
    CHECK(get(v, COLOR1) == (1u << 20));

    put(v, SWAP, 1, 2);
    put(v, LFB, 0x12345678, 2);
    for (unsigned i = 1; i < 64; ++i) put(v, COLOR1, i, 2);
    CHECK(voodoo_fifo_full(v));
    put(v, FBI_INIT0, (1 << 13) | (1 << 11), 2);
    CHECK(!voodoo_fifo_full(v) && v->memory_entries == 48);
    advance_frame(v);
    CHECK(get(v, LFB) == 0x12345678 && get(v, COLOR1) == 63);

    put(v, 0x200, (3 << 18) | (3 << 8) | (16 << 2), 2);
    put(v, SWAP, 1, 2);
    for (unsigned i = 0; i < 48; ++i) put(v, COLOR1, i, 2);
    CHECK(((get(v, 0) >> 12) & 0xffff) == 512 - 48);
    for (unsigned i = 48; i < 576; ++i) put(v, COLOR1, i, 2);
    CHECK(voodoo_fifo_full(v) && ((get(v, 0) >> 12) & 0xffff) == 0);
}

static void test_lfb_read_order(voodoo_state *v)
{
    voodoo_reset(v);
    put(v, FBI_INIT2, 1 << 11, 2);
    put(v, LFB, 0x07e0f800, 2);
    put(v, LFB_MODE, 1 << 9, 2);
    CHECK(get(v, LFB) == 0x07e0001f);
    put(v, LFB_MODE, (3 << 9) | (1 << 15), 2);
    CHECK(get(v, LFB) == 0x001f07e0);
    put(v, LFB_MODE, (1 << 9) | (1 << 16), 2);
    CHECK(get(v, LFB) == 0x1f00e007);
    put(v, LFB_MODE, 15 | (2 << 6) | (1 << 9), 2);
    put(v, LFB, 0x12345678, 2);
    CHECK(get(v, LFB) == 0x12345678);
}

int main(void)
{
    voodoo_state v = {
        .framebuffer = calloc(VOODOO_FB_PIXELS, sizeof(uint16_t)),
        .texture_ram = {calloc(VOODOO_TEXTURE_BYTES, 1), calloc(VOODOO_TEXTURE_BYTES, 1)},
    };
    if (!v.framebuffer || !v.texture_ram[0] || !v.texture_ram[1]) {
        ++failures;
    } else {
        test_upload(&v);
        test_scanout_and_fifo(&v);
        test_swap_notifications(&v);
        test_register_alias_and_reset(&v);
        test_programmed_video_clock(&v);
        memset(v.framebuffer, 0, VOODOO_FB_PIXELS * sizeof(uint16_t));
        test_mipmap_and_raster(&v);
        test_texture_stages(&v);
        test_lfb_read_order(&v);
        test_fifo_pressure(&v);
        test_swap_timing(&v);
        test_sync_pulse(&v);
        test_clut(&v);
        test_register_dispatch(&v);
        test_lfb_pipeline(&v);
        test_blend_factors(&v);
        test_lfb_formats(&v);
    }
    voodoo_reset(&v);
    free(v.texture_ram[1]);
    free(v.texture_ram[0]);
    free(v.framebuffer);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
