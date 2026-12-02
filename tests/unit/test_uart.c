/*
 * If unmapped reads return 0xff for LSR, the guest debugger sees DR set and
 * continuously echoes phantom input. LSR=0x60 lets it stop at "kdebug>".
 */
#include "core/uart.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int checks   = 0;

#define CHECK(cond) do {                                                  \
        checks++;                                                         \
        if (!(cond)) {                                                    \
            failures++;                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                 \
    } while (0)

#define CHECK_EQ(got, want) do {                                          \
        checks++;                                                         \
        long long g_ = (long long)(got), w_ = (long long)(want);           \
        if (g_ != w_) {                                                   \
            failures++;                                                   \
            printf("FAIL %s:%d: got 0x%llx want 0x%llx\n", __FILE__,      \
                   __LINE__, (unsigned long long)g_,                      \
                   (unsigned long long)w_);                               \
        }                                                                 \
    } while (0)

static void test_reset_lsr(void)
{
    uart_dev u;
    memset(&u, 0xff, sizeof u);
    uart_reset(&u);

    uint8_t v = 0;
    CHECK(uart_read(&u, 5, &v) == 1);
    CHECK_EQ(v, UART_LSR_THRE | UART_LSR_TEMT);
    CHECK_EQ(v, 0x60);
    CHECK_EQ(v & UART_LSR_DR, 0);
    CHECK_EQ(u.lsr, 0x60);
    CHECK_EQ(u.tx_bytes, 0);
}

static void test_transmit_interrupt_acknowledgement(void)
{
    uart_dev u;
    uart_reset(&u);
    uint8_t value = 0;
    CHECK(uart_write(&u, 2, 1));
    CHECK(uart_write(&u, 1, 0xf2));
    CHECK(uart_read(&u, 1, &value) && value == 2);
    CHECK(uart_write(&u, 4, 0xe8));
    CHECK(uart_read(&u, 4, &value) && value == 8);
    CHECK(uart_read(&u, 2, &value) && value == 0xc2);
    CHECK(uart_read(&u, 2, &value) && value == 0xc1);
    CHECK(uart_write(&u, 0, 'A'));
    CHECK_EQ(u.tx_bytes, 1);
    CHECK_EQ(u.out_head, 'A');
    CHECK(uart_read(&u, 5, &value) && value == 0x60);
    CHECK(uart_read(&u, 2, &value) && value == 0xc2);
    CHECK(uart_read(&u, 2, &value) && value == 0xc1);
}

/* DLAB selects the divisor registers at offsets 0 and 1. */
static void test_loopback_receive(void)
{
    uart_dev u;
    uart_reset(&u);
    CHECK(uart_write(&u, 4, 0x18));
    CHECK(uart_write(&u, 1, 7));
    CHECK(uart_write(&u, 0, 'Q'));
    CHECK(uart_write(&u, 0, 'R'));
    uint8_t value = 0;
    CHECK(uart_read(&u, 2, &value) && value == 6);
    CHECK(uart_read(&u, 5, &value) && value == 0x63);
    CHECK(uart_read(&u, 2, &value) && value == 4);
    CHECK(uart_read(&u, 0, &value) && value == 'Q');
    CHECK(uart_read(&u, 2, &value) && value == 2);
    CHECK(uart_read(&u, 0, &value) && value == 0);
    CHECK(uart_write(&u, 2, 1));
    CHECK(uart_write(&u, 0, 'a'));
    CHECK(uart_write(&u, 0, 'b'));
    CHECK(uart_write(&u, 0, 'c'));
    CHECK(uart_read(&u, 2, &value) && value == 0xc4);
    CHECK(uart_read(&u, 0, &value) && value == 'a');
    CHECK(uart_read(&u, 0, &value) && value == 'b');
    CHECK(uart_write(&u, 2, 3));
    CHECK(uart_read(&u, 0, &value) && value == 0);
    CHECK(uart_read(&u, 2, &value) && value == 0xc2);
    CHECK(uart_read(&u, 2, &value) && value == 0xc1);
}

static void test_dlab(void)
{
    uart_dev u;
    uart_reset(&u);

    CHECK(uart_write(&u, 3, 0x83) == 1); /* LCR: 8N1 + DLAB */
    CHECK_EQ(u.lcr, 0x83);

    CHECK(uart_write(&u, 0, 0x01) == 1); /* DLL */
    CHECK(uart_write(&u, 1, 0x00) == 1); /* DLM */
    CHECK_EQ(u.dll, 0x01);
    CHECK_EQ(u.dlm, 0x00);
    /* Writing the divisor must not transmit a byte. */
    CHECK_EQ(u.tx_bytes, 0);

    uint8_t v = 0;
    CHECK(uart_read(&u, 0, &v) == 1);
    CHECK_EQ(v, 0x01);
    CHECK(uart_read(&u, 1, &v) == 1);
    CHECK_EQ(v, 0x00);

    CHECK(uart_write(&u, 3, 0x03) == 1);
    CHECK(uart_write(&u, 1, 0x02) == 1);
    CHECK_EQ(u.ier, 0x02);
}

static void test_port_ownership(void)
{
    uart_dev u;
    uart_reset(&u);

    uint8_t v = 0;
    for (unsigned o = 0; o <= 7; o++)
        CHECK_EQ(uart_read(&u, o, &v), 1);
    CHECK_EQ(uart_read(&u, 8, &v), 0);
    CHECK_EQ(uart_read(&u, 0xff, &v), 0);
    CHECK_EQ(uart_write(&u, 8, 0), 0);
    CHECK_EQ(uart_read(&u, 0, NULL), 0);
    CHECK_EQ(uart_write(NULL, 0, 0), 0);
    CHECK_EQ(uart_read(NULL, 0, &v), 0);
}

/* DR remains set only while receive bytes are queued. */
static void test_rx_data_ready(void)
{
    uart_dev u;
    uart_reset(&u);

    uint8_t v = 0;
    uart_read(&u, 5, &v);
    CHECK_EQ(v & UART_LSR_DR, 0);

    static const uint8_t feed[] = { 'h', 'i' };
    u.rx_inject      = feed;
    u.rx_inject_len  = 2;
    u.rx_inject_pos  = 0;
    u.rbr            = feed[0];
    u.rx_inject_pos  = 1;
    u.rx_ready       = 1;

    uart_read(&u, 5, &v);
    CHECK(v & UART_LSR_DR);

    CHECK(uart_read(&u, 0, &v) == 1);
    CHECK_EQ(v, 'h');
    uart_read(&u, 5, &v);
    CHECK(v & UART_LSR_DR);

    CHECK(uart_read(&u, 0, &v) == 1);
    CHECK_EQ(v, 'i');
    uart_read(&u, 5, &v);
    CHECK_EQ(v & UART_LSR_DR, 0);
}

/* MSR 0xb0 sets CTS, DSR and DCD and leaves RI clear. */
static void test_reset_registers(void)
{
    static const struct { int reg; uint8_t want; const char *name; } t[] = {
        { 0, 0x00, "RBR" }, { 1, 0x00, "IER" }, { 2, 0x01, "IIR" },
        { 3, 0x00, "LCR" }, { 4, 0x00, "MCR" }, { 5, 0x60, "LSR" },
        { 6, 0xb0, "MSR" }, { 7, 0x00, "SCR" },
    };

    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        uart_dev u;
        uart_reset(&u);
        uint8_t v = 0xff;
        CHECK(uart_read(&u, (uint16_t)t[i].reg, &v) == 1);
        checks++;
        if (v != t[i].want) {
            failures++;
            printf("FAIL %s: %s reset value got 0x%02x want 0x%02x\n",
                   __FILE__, t[i].name, v, t[i].want);
        }
    }
}

static void test_msr(void)
{
    uart_dev u;
    uart_reset(&u);

    uint8_t v = 0;
    CHECK(uart_read(&u, 6, &v) == 1);
    CHECK_EQ(v, 0xb0);
}

static void test_scratch(void)
{
    uart_dev u;
    uart_reset(&u);

    CHECK(uart_write(&u, 7, 0x5a) == 1);
    uint8_t v = 0;
    CHECK(uart_read(&u, 7, &v) == 1);
    CHECK_EQ(v, 0x5a);
}

static void test_attach(void)
{
    uart_dev u;
    memset(&u, 0, sizeof u);
    uart_attach(&u, 1);
    CHECK_EQ(u.present, 1);

    uint8_t v = 0;
    uart_read(&u, 5, &v);
    CHECK_EQ(v, 0x60);
}

int main(void)
{
    test_reset_lsr();
    test_transmit_interrupt_acknowledgement();
    test_loopback_receive();
    test_dlab();
    test_port_ownership();
    test_rx_data_ready();
    test_reset_registers();
    test_msr();
    test_scratch();
    test_attach();

    printf("test_uart: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
