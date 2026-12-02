/*
 * Exercise the original DMA-to-codec path: sample clock (0x4276f0), decode
 * (0x427350/0x4275f0), DMA fetch (0x426d30), then address/count update (0x426cb0).
 */
#include "core/dma.h"
#include "core/cs4231.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_EQ(got, want)                                                   \
    do {                                                                     \
        long long g_ = (long long)(got);                                     \
        long long w_ = (long long)(want);                                    \
        if (g_ != w_) {                                                      \
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",              \
                    __FILE__, __LINE__, g_, w_);                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

/* Seed the fake bus with a repeating 0x00-0xff ramp. */
static uint8_t g_ram[0x100000];

static int bus_read(void *user, uint32_t phys, uint8_t *out)
{
    (void)user;
    if (phys >= sizeof g_ram) return -1;
    *out = g_ram[phys];
    return 0;
}

/* ------------------------------------------------------------------ */

/*
 * DMA physical address is (page << 16)
 * addr.
 */
static void test_phys_addr(void)
{
    static dma_dev d;
    dma_reset(&d);

    CHECK_EQ(dma_channel_phys(&d, 0), 0u);

    d.page[1] = 0x01;
    d.addr[1] = 0x2340;
    CHECK_EQ(dma_channel_phys(&d, 1), 0x012340u);

    d.page[3] = 0x08;
    d.addr[3] = 0xffff;
    CHECK_EQ(dma_channel_phys(&d, 3), 0x08ffffu);

    CHECK_EQ(dma_channel_phys(&d, 99), 0u);
    CHECK_EQ(dma_channel_phys(NULL, 0), 0u);
}

static void test_read_byte(void)
{
    static dma_dev d;
    dma_reset(&d);
    memset(g_ram, 0, sizeof g_ram);
    for (unsigned i = 0; i < 0x100; i++) g_ram[0x10000 + i] = (uint8_t)i;

    d.page[1] = 0x01;
    d.addr[1] = 0x0000;
    d.count[1] = 0x00ff;
    d.mask = 0x00;

    for (uint8_t i = 0; i < 8; i++) {
        uint8_t b = 0xff;
        CHECK_EQ(dma_channel_read_byte(&d, 1, bus_read, NULL, &b), 0);
        CHECK_EQ(b, i);
    }
    CHECK_EQ(d.addr[1], 8u);
    CHECK_EQ(d.count[1], 0x00f7u);
}

/* A masked channel cannot satisfy DREQ. */
static void test_masked_channel(void)
{
    static dma_dev d;
    dma_reset(&d);
    d.mask = 0x0f;

    uint8_t b = 0xff;
    CHECK(dma_channel_read_byte(&d, 1, bus_read, NULL, &b) < 0);
    CHECK_EQ(b, 0xffu);
    CHECK_EQ(d.addr[1], 0u);

    d.mask = 0x00;
    CHECK_EQ(dma_channel_read_byte(&d, 1, bus_read, NULL, &b), 0);
}

/* The 16-bit address wraps to zero and the count wraps to 0xffff. */
static void test_wrap(void)
{
    static dma_dev d;
    dma_reset(&d);
    d.page[0] = 0x02;
    d.addr[0] = 0xffff;
    d.count[0] = 0x0000;
    d.mask = 0x00;

    uint8_t b = 0;
    CHECK_EQ(dma_channel_read_byte(&d, 0, bus_read, NULL, &b), 0);
    CHECK_EQ(d.addr[0], 0u);
    CHECK_EQ(d.count[0], 0xffffu);
    CHECK_EQ(dma_channel_phys(&d, 0), 0x020000u);
}

/* A rejected bus read leaves the DMA address unchanged. */
static void test_bad_addr(void)
{
    static dma_dev d;
    dma_reset(&d);
    d.page[0] = 0xff;
    d.addr[0] = 0xffff;                  /* phys = 0xffffff > 1MB */
    d.mask = 0x00;

    uint8_t b = 0;
    CHECK(dma_channel_read_byte(&d, 0, bus_read, NULL, &b) < 0);
    CHECK_EQ(d.addr[0], 0xffffu);
}

/* At 44100 Hz, one second produces 44100 frames. Only 4096 fit in the queue. */
static void test_clock_rate(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    CHECK_EQ(c.rate, 8000u);

    c.rate = 44100;
    uint32_t due = cs4231_tick(&c, 66666666u, 66666666u);
    CHECK_EQ(due, 4096u);
    CHECK_EQ(c.queued, 4096u);
    CHECK_EQ(c.underruns, 44100u - 4096u);
}

static void test_clock_scale(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.rate = 8000;

    uint32_t due = cs4231_tick(&c, 66666666u / 8u, 66666666u);
    CHECK(due >= 999 && due <= 1001);
}

/* Segmented ticks must accumulate the same sample count as a single tick. */
static void test_clock_no_drift(void)
{
    static cs4231_dev a, b;
    cs4231_reset(&a);
    cs4231_reset(&b);
    a.rate = b.rate = 44100;

    uint32_t da = cs4231_tick(&a, 66666666u, 66666666u);

    uint32_t db = 0;
    for (int i = 0; i < 100; i++)
        db += cs4231_tick(&b, 66666666u / 100u, 66666666u);

    CHECK_EQ(da, db);
}

static void test_take(void)
{
    static cs4231_dev c;
    cs4231_reset(&c);
    c.rate = 44100;
    cs4231_tick(&c, 66666666u, 66666666u);   /* queued = 4096 */

    CHECK_EQ(c.queued, 4096u);
    cs4231_take(&c, 100);
    CHECK_EQ(c.queued, 3996u);
    CHECK_EQ(c.played, 100u);

    cs4231_take(&c, 999999);
    CHECK_EQ(c.queued, 0u);
    CHECK_EQ(c.played, 4096u);
}

static void test_end_to_end(void)
{
    static dma_dev d;
    static cs4231_dev c;
    dma_reset(&d);
    cs4231_reset(&c);

    memset(g_ram, 0, sizeof g_ram);
    for (unsigned i = 0; i < 0x10000; i++)
        g_ram[0x10000 + i] = (uint8_t)(i & 0xff);

    /* DMA ch1 -> phys 0x10000 */
    d.page[1] = 0x01;
    d.addr[1] = 0x0000;
    d.count[1] = 0xffff;
    d.mask = 0x00;

    c.rate = 44100;
    cs4231_tick(&c, 66666666u, 66666666u);   /* queued = 4096 */

    /* Compare the first 1000 decoded samples against the RAM pattern. */
    uint32_t taken = 0;
    while (c.queued > 0 && taken < 1000) {
        uint8_t b = 0;
        if (dma_channel_read_byte(&d, 1, bus_read, NULL, &b) != 0) break;
        if (b != (uint8_t)(taken & 0xff)) break;
        c.last_byte = b;
        cs4231_take(&c, 1);
        taken++;
    }
    CHECK_EQ(taken, 1000u);
    CHECK_EQ(d.addr[1], 1000u);
    CHECK_EQ(c.played, 1000u);
    CHECK_EQ(c.last_byte, (uint8_t)999);
}

static void test_null(void)
{
    uint8_t b = 0;
    CHECK(dma_channel_read_byte(NULL, 0, bus_read, NULL, &b) < 0);
    CHECK(dma_channel_read_byte(NULL, 0, NULL, NULL, &b) < 0);
    CHECK_EQ(cs4231_tick(NULL, 1000, 66666666u), 0u);
    CHECK_EQ(cs4231_tick(NULL, 0, 0), 0u);
    cs4231_take(NULL, 10);
}

int main(void)
{
    test_phys_addr();
    test_read_byte();
    test_masked_channel();
    test_wrap();
    test_bad_addr();
    test_clock_rate();
    test_clock_scale();
    test_clock_no_drift();
    test_take();
    test_end_to_end();
    test_null();

    if (failures) {
        fprintf(stderr, "test_dma_audio: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_dma_audio: all checks passed\n");
    return 0;
}
