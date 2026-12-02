/*
 * DP8390 register expectations come from the original handlers: reset at
 * FUN_0042d6c0, register read/write at FUN_0042dcf0/FUN_0042df40, data port at
 * FUN_0042db90, and transmit completion at FUN_0042d7a0.
 */
#include <stdio.h>
#include <string.h>

#include "core/ne2000.h"

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

#define CHECK_EQ(got, want) do { \
    long long g_ = (long long)(got), w_ = (long long)(want); \
    if (g_ != w_) { \
        printf("FAIL %s:%d  got %lld (0x%llx) want %lld (0x%llx)\n", \
               __FILE__, __LINE__, g_, g_, w_, w_); \
        failures++; \
    } \
} while (0)

static ne2000_dev n;

static uint8_t rd(uint16_t off)
{
    uint8_t v = 0xcc;
    CHECK(ne2000_io_read(&n, (uint16_t)(NE2000_IO_BASE + off), &v) == 1);
    return v;
}

static void wr(uint16_t off, uint8_t v)
{
    CHECK(ne2000_io_write(&n, (uint16_t)(NE2000_IO_BASE + off), v) == 1);
}

static void test_ports(void)
{
    CHECK(ne2000_claims(0x00e0u) == 1);
    CHECK(ne2000_claims(0x00e1u) == 1);
    CHECK(ne2000_claims(0x00ffu) == 1);
    CHECK(ne2000_claims(0x00dfu) == 0);
    CHECK(ne2000_claims(0x0100u) == 0);
    CHECK(ne2000_claims(0x0030u) == 0);
}

static void test_reset_baseline(void)
{
    ne2000_reset(&n);
    CHECK_EQ(n.present, 1);
    CHECK_EQ(n.cr, 0x21);
    CHECK_EQ(n.pstart, 0x46);
    CHECK_EQ(n.pstop, 0x80);

    for (int i = 0; i < 8; i++) CHECK_EQ(n.mar[i], 0x57);

    CHECK_EQ(rd(0x00), 0x21);
    CHECK_EQ(rd(0x01), 0);
    CHECK_EQ(rd(0x02), 0);
    CHECK_EQ(rd(0x0a), 0x50);
    CHECK_EQ(rd(0x0b), 0x43);
}

static void test_page0(void)
{
    ne2000_reset(&n);

    wr(0x00, 0x00);
    CHECK_EQ(rd(0x00), 0x01);

    wr(0x01, 0x46); CHECK_EQ(n.pstart, 0x46);
    wr(0x02, 0x48); CHECK_EQ(n.pstop, 0x48);
    wr(0x03, 0x44); CHECK_EQ(rd(0x03), 0x44);   /* BNRY */
    wr(0x04, 0x45); CHECK_EQ(rd(0x04), 0x00);   /* write TPSR, read TSR */
    wr(0x0c, 0xff); CHECK_EQ(n.rcr, 0x3f);
    wr(0x0d, 0xff); CHECK_EQ(n.tcr, 0x1f);
    wr(0x0e, 0xff); CHECK_EQ(n.dcr, 0x7f);

    wr(0x05, 0x34); wr(0x06, 0x12);             /* TBCR = 0x1234 */
    CHECK_EQ(n.tbcr, 0x1234);
    wr(0x08, 0x78); wr(0x09, 0x56);             /* RSAR = 0x5678 */
    CHECK_EQ(n.rsar, 0x5678);
    wr(0x0a, 0xbc); wr(0x0b, 0x9a);             /* RBCR = 0x9abc */
    CHECK_EQ(n.rbcr, 0x9abc);
}

/* Writing a one to ISR clears the corresponding bit. */
static void test_isr_w1c(void)
{
    ne2000_reset(&n);
    wr(0x00, 0x00);

    n.isr = 0x7f;
    CHECK_EQ(rd(0x07), 0x7f);

    wr(0x07, 0x01);
    CHECK_EQ(rd(0x07), 0x7e);
    wr(0x07, 0x7e);
    CHECK_EQ(rd(0x07), 0x00);
}

static void test_imr_mask(void)
{
    ne2000_reset(&n);
    wr(0x00, 0x00);
    wr(0x0f, 0xff);
    CHECK_EQ(n.imr, 0x7f);
}

static void test_page1(void)
{
    ne2000_reset(&n);
    wr(0x00, 0x40);

    CHECK_EQ(rd(0x01), 0x00);
    CHECK_EQ(rd(0x02), 0xe0);
    CHECK_EQ(rd(0x03), 0x4c);

    for (int i = 0; i < 6; i++) wr((uint16_t)(0x01 + i), (uint8_t)(0xa0 + i));
    for (int i = 0; i < 6; i++) CHECK_EQ(rd((uint16_t)(0x01 + i)), 0xa0 + i);

    /* CURR (0x07) */
    wr(0x07, 0x47);
    CHECK_EQ(rd(0x07), 0x47);

    /* MAR0-7 (0x08-0x0f) */
    for (int i = 0; i < 8; i++) wr((uint16_t)(0x08 + i), (uint8_t)i);
    for (int i = 0; i < 8; i++) CHECK_EQ(rd((uint16_t)(0x08 + i)), i);
}

static void test_page2(void)
{
    ne2000_reset(&n);
    wr(0x00, 0x80);

    /*
     * Page 2 reads OR fixed bits into RCR, TCR, DCR, and IMR (0xc0, 0xe0, 0x80, and
     * 0x80).
     */
    n.rcr = 0x04; n.tcr = 0x02; n.dcr = 0x09; n.imr = 0x05;
    CHECK_EQ(rd(0x0c), 0xc4);
    CHECK_EQ(rd(0x0d), 0xe2);
    CHECK_EQ(rd(0x0e), 0x89);
    CHECK_EQ(rd(0x0f), 0x85);
}

/*
 * Remote DMA advances its address, decrements RBCR, and sets RDC when RBCR reaches
 * zero.
 */
static void test_remote_dma(void)
{
    ne2000_reset(&n);
    wr(0x00, 0x00);

    wr(0x08, 0x00); wr(0x09, 0x41);  /* RSAR = 0x4100 */
    wr(0x0a, 0x04); wr(0x0b, 0x00);  /* RBCR = 4 */
    const uint8_t payload[4] = { 0xde, 0xad, 0xbe, 0xef };
    for (int i = 0; i < 4; i++) wr(0x10, payload[i]);

    CHECK_EQ(n.rbcr, 0);
    CHECK((n.isr & 0x40) != 0);      /* RDC */
    CHECK_EQ(memcmp(&n.mem[0x4100], payload, 4), 0);

    wr(0x08, 0x00); wr(0x09, 0x41);
    wr(0x0a, 0x04); wr(0x0b, 0x00);
    for (int i = 0; i < 4; i++) CHECK_EQ(rd(0x10), payload[i]);

    /* Data-port reads return 0xff once RBCR is zero. */
    CHECK_EQ(rd(0x10), 0xff);

    wr(0x02, 0x48);
    wr(0x08, 0xff); wr(0x09, 0x47);
    wr(0x0a, 2);
    wr(0x10, 0x27);
    CHECK_EQ(n.rsar, 0x4600);
    wr(0x10, 0x56);
    wr(0x10, 0x99);
    CHECK_EQ(n.rsar, 0x4601);
    CHECK_EQ(n.mem[0x47ff], 0x27);
    CHECK_EQ(n.mem[0x4600], 0x56);
    CHECK_EQ(n.mem[0x4601], 0);
}

/* Setting CR[TXP] triggers transmit completion. */
static void test_transmit(void)
{
    ne2000_reset(&n);
    wr(0x00, 0x00);
    CHECK_EQ(n.isr & 0x02, 0);

    wr(0x00, 0x06);                  /* STA + TXP */
    CHECK((n.isr & 0x02) != 0);
    CHECK_EQ(n.cr & 0x04, 0);
    CHECK_EQ(n.tx_bytes, 0);         /* No frame was submitted. */
    CHECK_EQ(rd(0x04), 1);
}

/* A pending ISR bit raises an interrupt when its IMR bit is enabled. */
static void test_irq(void)
{
    ne2000_reset(&n);
    wr(0x00, 0x00);

    n.isr = 0x02;                    /* PTX */
    n.imr = 0x00;
    CHECK_EQ(ne2000_irq_pending(&n), 0);

    n.imr = 0x02;
    CHECK_EQ(ne2000_irq_pending(&n), 1);

    n.imr = 0x01;
    CHECK_EQ(ne2000_irq_pending(&n), 0);
}

static void test_reset_port(void)
{
    ne2000_reset(&n);
    wr(0x00, 0x00);
    wr(0x01, 0x99);

    CHECK_EQ(rd(0x1f), 0);          /* This RTL8029 resets on reads. */
    CHECK_EQ(n.cr, 0x21);
    CHECK_EQ(n.pstart, 0x99);
    CHECK_EQ(rd(0x07), 0x80);
    wr(0x07, 0x80);
    CHECK_EQ(rd(0x07), 0x80);
}

static void test_robust(void)
{
    uint8_t v;
    CHECK_EQ(ne2000_io_read(NULL, 0xe0, &v), 0);
    CHECK_EQ(ne2000_io_write(NULL, 0xe0, 0), 0);
    CHECK_EQ(ne2000_irq_pending(NULL), 0);

    ne2000_reset(&n);
    CHECK_EQ(ne2000_io_read(&n, 0xe0, NULL), 0);
    n.present = 0;
    CHECK_EQ(ne2000_io_read(&n, 0xe0, &v), 0);
    CHECK_EQ(ne2000_io_write(&n, 0xe0, 0), 0);
}

int main(void)
{
    test_ports();
    test_reset_baseline();
    test_page0();
    test_isr_w1c();
    test_imr_mask();
    test_page1();
    test_page2();
    test_remote_dma();
    test_transmit();
    test_irq();
    test_reset_port();
    test_robust();

    if (failures) {
        printf("test_ne2000: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_ne2000: all checks passed (0 failures)\n");
    return 0;
}
