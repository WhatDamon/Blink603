/*
 * CR[TXP] transmits TBCR bytes starting at page TPSR. An RX entry contains status,
 * next page, little-endian length, frame bytes, and FCS. CURR and BNRY delimit the
 * receive ring.
 */
#include "core/ne2000.h"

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

static ne2000_dev g_n;

static void setup(void)
{
    memset(&g_n, 0, sizeof g_n);
    ne2000_reset(&g_n);
    g_n.cr = 0x22;
    g_n.rcr = 4;
    g_n.curr = g_n.pstart;
    g_n.bnry = g_n.pstop - 1;
}

static void stage_tx(ne2000_dev *n, uint8_t page, const uint8_t *data, uint16_t len)
{
    ne2000_io_write(n, NE2000_IO_BASE + 0x04, page);
    ne2000_io_write(n, NE2000_IO_BASE + 0x05, (uint8_t)(len & 0xff));
    ne2000_io_write(n, NE2000_IO_BASE + 0x06, (uint8_t)(len >> 8));

    memcpy(n->mem + (size_t)page * 256u, data, len);

    /* Setting TXP completes one transmission in the original. */
    ne2000_io_write(n, NE2000_IO_BASE + 0x00, 0x26);   /* STA|TXP|RD2 */
}

/* ------------------------------------------------------------------ */

static void test_tx_capture(void)
{
    setup();

    uint8_t frame[64];
    for (int i = 0; i < 64; i++) frame[i] = (uint8_t)(0xa0 + i);

    stage_tx(&g_n, 0x46, frame, 60);

    CHECK((g_n.isr & 0x02) != 0);
    CHECK_EQ(g_n.tx_bytes, 1u);

    uint8_t out[128];
    int n = ne2000_take_tx(&g_n, out, sizeof out);
    CHECK_EQ(n, 60);
    CHECK_EQ(memcmp(out, frame, 60), 0);

    /* The host may consume each captured frame once. */
    CHECK_EQ(ne2000_take_tx(&g_n, out, sizeof out), 0);
}

static void test_tx_zero_len(void)
{
    setup();

    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x04, 0x46);
    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x05, 0x00);
    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x06, 0x00);
    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x00, 0x24);

    uint8_t out[128];
    CHECK_EQ(ne2000_take_tx(&g_n, out, sizeof out), 0);
}

static void test_tx_oversize(void)
{
    setup();

    /* The capture buffer holds at most 1600 bytes. */
    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x04, 0x46);
    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x05, 0xff);
    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x06, 0xff);   /* 65535 */
    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x00, 0x24);

    uint8_t out[2048];
    CHECK_EQ(ne2000_take_tx(&g_n, out, sizeof out), 0);
}

static void test_rx_push(void)
{
    setup();

    uint8_t frame[12] = { 0xff,0xff,0xff,0xff,0xff,0xff,
                          0x00,0xe0,0x4c,0x42,0x65,0x00 }; /* src */
    CHECK_EQ(ne2000_push_rx(&g_n, frame, sizeof frame), 0);

    CHECK((g_n.isr & 0x01) != 0);
    CHECK_EQ(g_n.rx_bytes, 12u);

    /* Broadcast status and the byte count for a padded Ethernet frame. */
    const uint8_t *p = g_n.mem + (size_t)0x46 * 256u;
    CHECK_EQ(p[0], 0x21);
    CHECK(p[1] >= 0x47 && p[1] <= 0x80);

    uint16_t total = (uint16_t)(p[2] | ((uint16_t)p[3] << 8));
    CHECK_EQ(total, 64);

    CHECK_EQ(memcmp(p + 4, frame, 12), 0);

    CHECK(g_n.curr == p[1]);
}

static void test_rx_ring_wrap(void)
{
    setup();

    uint8_t frame[300];
    memset(frame, 0x5a, sizeof frame);
    memset(frame, 0xff, 6);
    g_n.curr = g_n.pstop - 1;
    g_n.bnry = g_n.pstart + 2;
    CHECK_EQ(ne2000_push_rx(&g_n, frame, sizeof frame), 0);
    CHECK_EQ(g_n.curr, g_n.pstart + 1);
    CHECK_EQ(g_n.bnry, g_n.pstart + 2);
    CHECK_EQ(g_n.mem[0x7f01], 0x47);
    CHECK(memcmp(g_n.mem + 0x7f04, frame, 252) == 0);
    CHECK(memcmp(g_n.mem + 0x4600, frame + 252, 48) == 0);
    CHECK(ne2000_push_rx(&g_n, frame, sizeof frame) < 0);
    CHECK(g_n.isr & 0x10);
    CHECK_EQ(g_n.curr, 0x47);
}

static void test_rx_filters(void)
{
    setup();
    uint8_t frame[60] = {2, 1, 2, 3, 4, 5};
    CHECK(ne2000_push_rx(&g_n, frame, sizeof frame) < 0);
    CHECK_EQ(g_n.curr, g_n.pstart);
    memcpy(frame, g_n.par, 6);
    CHECK_EQ(ne2000_push_rx(&g_n, frame, sizeof frame), 0);
    memset(frame, 0xff, 6);
    g_n.rcr = 0;
    CHECK(ne2000_push_rx(&g_n, frame, sizeof frame) < 0);
    g_n.rcr = 0x10;
    CHECK_EQ(ne2000_push_rx(&g_n, frame, sizeof frame), 0);
    g_n.rcr = 0x30;
    CHECK(ne2000_push_rx(&g_n, frame, sizeof frame) < 0);
}

static void test_rx_rejects(void)
{
    setup();

    /*
     * The receive ring spans 58 pages (14848 bytes). Use a frame larger than both
     * the ring and the 32 KiB board memory.
     */
    static uint8_t big[NE2000_MEM_SIZE];
    memset(big, 0, sizeof big);

    CHECK(ne2000_push_rx(&g_n, NULL, 10) < 0);
    CHECK(ne2000_push_rx(&g_n, big, 0) < 0);
    CHECK(ne2000_push_rx(&g_n, big, sizeof big) < 0);
}

static void test_take_tx_null(void)
{
    uint8_t buf[16];
    CHECK_EQ(ne2000_take_tx(NULL, buf, sizeof buf), 0);
    CHECK_EQ(ne2000_take_tx(&g_n, NULL, sizeof buf), 0);
    CHECK_EQ(ne2000_push_rx(NULL, buf, sizeof buf), -1);
}

static void test_irq_from_rx(void)
{
    setup();

    ne2000_io_write(&g_n, NE2000_IO_BASE + 0x0f, 0x01);
    CHECK_EQ(ne2000_irq_pending(&g_n), 0);

    uint8_t frame[20];
    memset(frame, 0x11, sizeof frame);
    memset(frame, 0xff, 6);
    ne2000_push_rx(&g_n, frame, sizeof frame);

    /* A pending receive with PRX enabled raises IRQ 18. */
    CHECK_EQ(ne2000_irq_pending(&g_n), 1);
}

int main(void)
{
    test_tx_capture();
    test_tx_zero_len();
    test_tx_oversize();
    test_rx_push();
    test_rx_ring_wrap();
    test_rx_filters();
    test_rx_rejects();
    test_take_tx_null();
    test_irq_from_rx();

    if (failures) {
        fprintf(stderr, "test_ne2000_net: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_ne2000_net: all checks passed\n");
    return 0;
}
