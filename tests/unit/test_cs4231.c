/*
 * Original port dispatch at 0x401ec4 maps the CS4231 at 0x830-0x833. Writes to
 * 0x80000830/31 select and update register 5. The reset values come from the
 * original -v dump.
 */
#include "core/cs4231.h"

#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK_EQ(a, b)                                                    \
    do {                                                                  \
        checks++;                                                         \
        long va_ = (long)(a), vb_ = (long)(b);                            \
        if (va_ != vb_) {                                                 \
            failures++;                                                   \
            printf("FAIL %s:%d: got %ld want %ld\n",                      \
                   __FILE__, __LINE__, va_, vb_);                         \
        }                                                                 \
    } while (0)

static void test_ports(void)
{
    for (uint16_t p = 0x830; p <= 0x833; p++) CHECK_EQ(cs4231_claims(p), 1);

    CHECK_EQ(cs4231_claims(0x530), 0);
    CHECK_EQ(cs4231_claims(0x531), 0);

    CHECK_EQ(cs4231_claims(0x82f), 0);
    CHECK_EQ(cs4231_claims(0x834), 0);
    CHECK_EQ(cs4231_claims(0x1f0), 0);
    CHECK_EQ(cs4231_claims(0x3f8), 0);
}

static void test_reset_baseline(void)
{
    cs4231_dev c;
    cs4231_reset(&c);

    CHECK_EQ(c.index, 0x40);
    CHECK_EQ(c.rate, 8000);
    CHECK_EQ(c.play_count, 0);
    CHECK_EQ(c.frames, 0);
    CHECK_EQ(c.underruns, 0);
    CHECK_EQ(c.irq, 0);

    static const uint8_t want[CS4231_REG_COUNT] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x80,
        0x00, 0x08, 0x00, 0x00, 0x8a, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xa0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    for (unsigned i = 0; i < CS4231_REG_COUNT; i++)
        CHECK_EQ(c.regs[i], want[i]);
}

static void test_index_data(void)
{
    cs4231_dev c;
    cs4231_reset(&c);

    CHECK_EQ(cs4231_io_write(&c, 0x830, 0x05), 1);
    CHECK_EQ(c.index, 0x05);
    CHECK_EQ(cs4231_io_write(&c, 0x831, 0xa5), 1);
    CHECK_EQ(c.regs[5], 0xa5);

    CHECK_EQ(c.regs[4], 0x00);
    CHECK_EQ(c.regs[6], 0x80);

    /*
     * Register 12 resets with bit 6 clear, so index 0xff selects slot 0x0f. The
     * index register itself retains seven bits.
     */
    cs4231_io_write(&c, 0x830, 0xff);
    CHECK_EQ(c.index, 0x7f);
    cs4231_io_write(&c, 0x831, 0x5a);
    CHECK_EQ(c.regs[0x0f], 0x5a);
    CHECK_EQ(c.regs[0x1f], 0x00);
}

static void test_reject_foreign(void)
{
    cs4231_dev c;
    cs4231_reset(&c);

    CHECK_EQ(cs4231_io_write(&c, 0x530, 0x05), 0);
    CHECK_EQ(c.index, 0x40);
    CHECK_EQ(cs4231_io_write(&c, 0x1f0, 0xa5), 0);
}

static void test_read_index(void)
{
    cs4231_dev c;
    cs4231_reset(&c);

    uint8_t v = 0;
    cs4231_io_write(&c, 0x830, 0x0c);
    CHECK_EQ(cs4231_io_read(&c, 0x830, &v), 1);
    CHECK_EQ(v, 0x0c);

    CHECK_EQ(cs4231_io_read(&c, 0x530, &v), 0);
}

static void test_index_mask(void)
{
    cs4231_dev c;
    cs4231_reset(&c);

    CHECK_EQ((c.regs[12] & 0x40), 0);
    cs4231_io_write(&c, 0x830, 0x13);
    cs4231_io_write(&c, 0x831, 0xa5);
    CHECK_EQ(c.regs[0x03], 0xa5);      /* 0x13 & 0x0f = 0x03 */
    CHECK_EQ(c.regs[0x13], 0x00);

    /* Setting register 12 bit 6 expands the index mask to 0x1f. */
    cs4231_reset(&c);
    c.regs[12] = 0xca;                 /* bit6=1 */
    cs4231_io_write(&c, 0x830, 0x13);
    cs4231_io_write(&c, 0x831, 0x5a);
    CHECK_EQ(c.regs[0x13], 0x5a);
}

/* Writes to 0x0b and 0x19 are accepted without latching data. */
static void test_accept_only(void)
{
    cs4231_dev c;
    cs4231_reset(&c);
    cs4231_io_write(&c, 0x830, 0x0b);
    cs4231_io_write(&c, 0x831, 0xa5);
    CHECK_EQ(c.regs[11], 0x00);
}

/* Only bit 6 of register 0x0c is writable. */
static void test_reg12_bit_merge(void)
{
    cs4231_dev c;
    cs4231_reset(&c);
    CHECK_EQ(c.regs[12], 0x8a);

    cs4231_io_write(&c, 0x830, 0x0c);
    cs4231_io_write(&c, 0x831, 0xa5);
    CHECK_EQ(c.regs[12], 0x8a);

    cs4231_io_write(&c, 0x831, 0xff);
    CHECK_EQ(c.regs[12], 0xca);         /* 0x8a | 0x40 */
}

/* Writing register 8 recalculates the sample rate. */
static void test_rate_recompute(void)
{
    cs4231_dev c;

    /* The original rate is A[val & 1] / B[(val >> 1) & 7]. */
    static const struct { uint8_t v; unsigned want; } t[] = {
        { 0xa5, 18900 },
        { 0x00,  8000 },
        { 0x11,  5512 },   /* 16934400 / 3072 */
        { 0x12, 16000 },   /* 24576000 / 1536 */
    };

    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        cs4231_reset(&c);
        cs4231_io_write(&c, 0x830, 0x08);
        cs4231_io_write(&c, 0x831, t[i].v);
        CHECK_EQ(c.rate, t[i].want);
    }
}

int main(void)
{
    test_ports();
    test_reset_baseline();
    test_index_data();
    test_reject_foreign();
    test_read_index();
    test_index_mask();
    test_accept_only();
    test_reg12_bit_merge();
    test_rate_recompute();

    printf("test_cs4231: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
