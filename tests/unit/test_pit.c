/* PIT programming, count latches and IRQ tests. */
#include "core/pit.h"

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

static void test_ports(void)
{
    pit_dev p;
    pit_reset(&p);

    CHECK(pit_io_write(&p, 0x40, 0x9b) == 1);
    CHECK(pit_io_write(&p, 0x41, 0x00) == 1);
    CHECK(pit_io_write(&p, 0x42, 0x00) == 1);
    CHECK(pit_io_write(&p, 0x43, 0x34) == 1);

    /* Exercise the command and data mirrors used in the Win32 ROM probe. */
    CHECK(pit_io_write(&p, 0x5f, 0xb2) == 1);
    CHECK(pit_io_write(&p, 0x5e, 64) == 1);
    CHECK(pit_io_write(&p, 0x5a, 0) == 1);
    CHECK_EQ(p.ch[2].divisor, 64);
    CHECK_EQ(p.ch[2].mode, PIT_MODE1);
    CHECK(pit_io_write(&p, 0x3f, 0xff) == 0);
    CHECK(pit_io_write(&p, 0x60, 0xff) == 0);
    CHECK(pit_io_write(&p, 0x20, 0xff) == 0);

    uint8_t v;
    CHECK(pit_io_read(&p, 0x40, &v) == 1);
    CHECK(pit_io_read(&p, 0x43, &v) == 1);
    CHECK(pit_io_write(&p, 0x47, 0xc8) == 1);
    CHECK(pit_io_read(&p, 0x46, &v) == 1);
    CHECK_EQ(v, 0xb2);
    CHECK(pit_io_read(&p, 0x46, &v) == 1);
    CHECK_EQ(v, 64);
}

static void test_command_decode(void)
{
    pit_dev p;
    pit_reset(&p);

    /* Command 0x34 selects channel 0, LSB then MSB, mode 2, binary counting. */
    pit_io_write(&p, PIT_CMD, 0x34);
    CHECK_EQ(p.ch[0].rw, PIT_LSB_MSB);
    CHECK_EQ(p.ch[0].mode, PIT_MODE2);
    CHECK_EQ(p.ch[0].bcd, 0);
    CHECK_EQ(p.initialized, 1);

    pit_io_write(&p, PIT_CMD, 0x36);
    CHECK_EQ(p.ch[0].mode, PIT_MODE3);

    pit_io_write(&p, PIT_CMD, 0xb6);
    CHECK_EQ(p.ch[2].rw, PIT_LSB_MSB);
    CHECK_EQ(p.ch[2].mode, PIT_MODE3);

    pit_io_write(&p, PIT_CMD, 0x30);
    CHECK_EQ(p.ch[0].mode, PIT_MODE0);

    pit_io_write(&p, PIT_CMD, 0x14);
    CHECK_EQ(p.ch[0].rw, PIT_LSB);

    pit_io_write(&p, PIT_CMD, 0x24);
    CHECK_EQ(p.ch[0].rw, PIT_MSB);

    pit_io_write(&p, PIT_CMD, 0x04);
    CHECK_EQ(p.ch[0].rw, PIT_MSB);
}

static void test_load_16(void)
{
    pit_dev p;
    pit_reset(&p);

    /* The original write sequence 43:34 40:9b 40:2e sets divisor 0x2e9b (11931). */
    pit_io_write(&p, PIT_CMD, 0x34);
    pit_io_write(&p, PIT_CH0_DATA, 0x9b);
    CHECK_EQ(p.ch[0].latch_lsb, 1);
    CHECK_EQ(p.ch[0].divisor, 0);

    pit_io_write(&p, PIT_CH0_DATA, 0x2e);
    CHECK_EQ(p.ch[0].latch_lsb, 0);
    CHECK_EQ(p.ch[0].divisor, 0x2e9b);

    pit_io_write(&p, PIT_CMD, 0xb6);
    pit_io_write(&p, PIT_CH2_DATA, 0x00);
    pit_io_write(&p, PIT_CH2_DATA, 0x10);   /* 0x1000 */
    CHECK_EQ(p.ch[2].divisor, 0x1000);
    CHECK_EQ(p.ch[0].divisor, 0x2e9b);
}

static void test_single_byte(void)
{
    pit_dev p;
    pit_reset(&p);

    pit_io_write(&p, PIT_CMD, 0x14);
    pit_io_write(&p, PIT_CH0_DATA, 0x9b);
    CHECK_EQ(p.ch[0].divisor, 0x009b);

    pit_reset(&p);
    pit_io_write(&p, PIT_CMD, 0x24);
    pit_io_write(&p, PIT_CH0_DATA, 0x2e);
    CHECK_EQ(p.ch[0].divisor, 0x2e00);
}

static void test_uninitialized(void)
{
    pit_dev p;
    pit_reset(&p);
    CHECK_EQ(p.initialized, 0);

    pit_io_write(&p, PIT_CH0_DATA, 0x34);
    pit_io_write(&p, PIT_CH0_DATA, 0x12);
    CHECK_EQ(p.ch[0].divisor, 0x1234);

    /*
     * Writing a data byte alone leaves the channel uninitialized. A command word
     * initializes it.
     */
    pit_reset(&p);
    pit_io_write(&p, PIT_CMD, 0x34);
    CHECK_EQ(p.initialized, 1);
}

static void test_cmd_resets_progress(void)
{
    pit_dev p;
    pit_reset(&p);

    pit_io_write(&p, PIT_CMD, 0x34);
    pit_io_write(&p, PIT_CH0_DATA, 0x9b);
    CHECK_EQ(p.ch[0].latch_lsb, 1);

    /* A new command discards any partially written divisor. */
    pit_io_write(&p, PIT_CMD, 0x34);
    CHECK_EQ(p.ch[0].latch_lsb, 0);

    pit_io_write(&p, PIT_CH0_DATA, 0x2e);
    pit_io_write(&p, PIT_CH0_DATA, 0x01);
    CHECK_EQ(p.ch[0].divisor, 0x012e);
}

static void check_read(pit_dev *p, uint16_t port, uint8_t expected)
{
    uint8_t actual = 0xff;
    CHECK(pit_io_read(p, port, &actual));
    CHECK_EQ(actual, expected);
}

static void test_count_and_status_latches(void)
{
    pit_dev p;
    pit_reset(&p);
    pit_io_write(&p, PIT_CMD, 0x34);
    pit_io_write(&p, PIT_CH0_DATA, 0xe9);
    pit_io_write(&p, PIT_CH0_DATA, 0x03);
    pit_io_write(&p, PIT_CMD, 0x54);
    pit_io_write(&p, PIT_CH1_DATA, 0xc8);
    pit_io_write(&p, PIT_CMD, 0xa4);
    pit_io_write(&p, PIT_CH2_DATA, 0x02);

    check_read(&p, PIT_CH0_DATA, 0xe9);
    check_read(&p, PIT_CH0_DATA, 0x03);
    check_read(&p, PIT_CH1_DATA, 0xc8);
    check_read(&p, PIT_CH2_DATA, 0x02);
    pit_tick(&p, 125);
    pit_io_write(&p, PIT_CMD, 0x00);
    pit_io_write(&p, PIT_CMD, 0xcc);
    pit_tick(&p, 53);
    check_read(&p, PIT_CH0_DATA, 0x6c);
    check_read(&p, PIT_CH0_DATA, 0x03);
    check_read(&p, PIT_CH1_DATA, 0x94);
    check_read(&p, PIT_CH1_DATA, 0x4b);
    check_read(&p, PIT_CH2_DATA, 0xa4);
    check_read(&p, PIT_CH2_DATA, 0x01);
    check_read(&p, PIT_CH0_DATA, 0x37);
    check_read(&p, PIT_CH0_DATA, 0x03);
    check_read(&p, PIT_CMD, 0xff);
}

static void test_write_counter(void)
{
    pit_dev p;
    pit_reset(&p);
    CHECK_EQ(p.writes, 0);

    pit_io_write(&p, PIT_CMD, 0x34);
    CHECK_EQ(p.writes, 0);        /* The data-write counter excludes command bytes. */
    pit_io_write(&p, PIT_CH0_DATA, 0x9b);
    pit_io_write(&p, PIT_CH0_DATA, 0x2e);
    CHECK_EQ(p.writes, 2);

    pit_io_write(&p, 0x60, 0xff);
    CHECK_EQ(p.writes, 2);
}

static void test_tick_mode2_periodic(void)
{
    pit_dev p;
    pit_reset(&p);

    pit_io_write(&p, PIT_CMD, 0x34);
    pit_io_write(&p, PIT_CH0_DATA, 0x04);   /* divisor = 4 */
    pit_io_write(&p, PIT_CH0_DATA, 0x00);

    CHECK_EQ(p.ch[0].divisor, 4);
    CHECK_EQ(p.ch[0].mode, PIT_MODE2);
    CHECK_EQ(p.ch[0].running, 1);
    CHECK_EQ(p.ch[0].counter, 4);
    CHECK_EQ(p.ch[0].output, 1);

    CHECK_EQ(pit_tick(&p, 1), 0);
    CHECK_EQ(pit_tick(&p, 1), 0);
    CHECK_EQ(pit_tick(&p, 1), 0);
    CHECK_EQ(p.ch[0].counter, 1);
    CHECK_EQ(p.ch[0].output, 0);

    CHECK_EQ(pit_tick(&p, 1), 1);

    /* Rate-generator mode reloads at the terminal count. */
    CHECK_EQ(p.ch[0].running, 1);
    CHECK_EQ(p.ch[0].counter, 4);
    CHECK_EQ(p.ch[0].output, 1);

    CHECK_EQ(pit_tick(&p, 4), 1);

    CHECK_EQ((long long)p.ticks, 8);
}

static void test_mode2_gate_and_status(void)
{
    pit_dev p;
    pit_reset(&p);
    pit_io_write(&p, PIT_CMD, 0xb4);
    pit_io_write(&p, PIT_CH2_DATA, 4);
    pit_io_write(&p, PIT_CH2_DATA, 0);

    CHECK_EQ(pit_tick(&p, 11), 0);
    pit_io_write(&p, PIT_CMD, 0xe8); /* Latch channel 2 status. */
    pit_set_gate2(&p, 0);
    uint8_t status;
    CHECK_EQ(pit_io_read(&p, PIT_CH2_DATA, &status), 1);
    CHECK_EQ(status, 0x34);
    CHECK_EQ(p.ch[2].output, 1);
    CHECK_EQ(pit_tick(&p, 3), 0);
    CHECK_EQ(p.ch[2].output, 1);
    pit_set_gate2(&p, 1);
    CHECK_EQ(pit_tick(&p, 2), 0);
    CHECK_EQ(p.ch[2].output, 1);
    CHECK_EQ(pit_tick(&p, 1), 0);
    CHECK_EQ(p.ch[2].output, 0);
}

static void test_tick_mode0_single(void)
{
    pit_dev p;
    pit_reset(&p);

    pit_io_write(&p, PIT_CMD, 0x30);
    pit_io_write(&p, PIT_CH0_DATA, 0x03);
    pit_io_write(&p, PIT_CH0_DATA, 0x00);

    CHECK_EQ(p.ch[0].mode, PIT_MODE0);
    CHECK_EQ(p.ch[0].counter, 3);

    CHECK_EQ(pit_tick(&p, 2), 0);
    CHECK_EQ(pit_tick(&p, 1), 1);

    /* OUT stays high and no further IRQ is raised as the counter wraps. */
    CHECK_EQ(p.ch[0].counter, 65536);
    CHECK_EQ(p.ch[0].output, 1);
    CHECK_EQ(pit_tick(&p, 10), 0);
    CHECK_EQ(p.ch[0].counter, 65526);
    CHECK_EQ(pit_tick(&p, 65530), 0);
    CHECK_EQ(p.ch[0].counter, 65532);
}

static void test_tick_only_ch0_irq(void)
{
    pit_dev p;
    pit_reset(&p);

    /*
     * Command 0xb6 selects channel 2 via bits 6-7, LSB/MSB via bits 4-5, and mode 3
     * via bits 1-3. Channel 2 does not drive IRQ0.
     */
    pit_io_write(&p, PIT_CMD, 0xb6);
    pit_io_write(&p, PIT_CH2_DATA, 0x02);
    pit_io_write(&p, PIT_CH2_DATA, 0x00);

    CHECK_EQ(p.ch[2].mode, PIT_MODE3);
    CHECK_EQ(pit_tick(&p, 8), 0);
}

static void test_oneshot_retrigger(void)
{
    static const unsigned modes[] = {PIT_MODE1, PIT_MODE4, PIT_MODE5};
    for (unsigned i = 0; i < sizeof modes / sizeof *modes; ++i) {
        pit_dev p;
        pit_reset(&p);
        const unsigned mode = modes[i];
        const uint8_t status = (uint8_t)(0xb0 | mode << 1);
        pit_set_gate2(&p, 0);
        pit_io_write(&p, PIT_CMD, status);
        pit_io_write(&p, PIT_CH2_DATA, 64);
        pit_io_write(&p, PIT_CH2_DATA, 0);
        CHECK_EQ(pit_tick(&p, 107), 0);
        CHECK_EQ(p.ch[2].counter, 65493);
        pit_set_gate2(&p, 1);
        const uint32_t expected = mode == PIT_MODE4 ? 65493 : 64;
        CHECK_EQ(p.ch[2].counter, expected);
        pit_io_write(&p, PIT_CMD, 0xe8);
        check_read(&p, PIT_CH2_DATA, mode == PIT_MODE1 ? 0x32 : status);
        CHECK_EQ(pit_tick(&p, 107), 0);
        CHECK_EQ(p.ch[2].counter, mode == PIT_MODE4 ? 65386 : 65493);
        CHECK_EQ(p.ch[2].output, 1);
        pit_set_gate2(&p, 1);
        CHECK_EQ(p.ch[2].counter, mode == PIT_MODE4 ? 65386 : 65493);
    }
}

static void test_tick_zero_divisor(void)
{
    pit_dev p;
    pit_reset(&p);

    /* An encoded divisor of zero represents 65536. */
    pit_io_write(&p, PIT_CMD, 0x34);
    pit_io_write(&p, PIT_CH0_DATA, 0x00);
    pit_io_write(&p, PIT_CH0_DATA, 0x00);

    CHECK_EQ((long long)p.ch[0].reload_ticks, 0x10000);
    CHECK_EQ((long long)p.ch[0].counter, 0x10000);
    CHECK_EQ(pit_tick(&p, 1), 0);
    CHECK_EQ((long long)p.ch[0].counter, 0xffff);
}

int main(void)
{
    test_ports();
    test_command_decode();
    test_load_16();
    test_single_byte();
    test_uninitialized();
    test_cmd_resets_progress();
    test_count_and_status_latches();
    test_write_counter();
    test_tick_mode2_periodic();
    test_mode2_gate_and_status();
    test_tick_mode0_single();
    test_tick_only_ch0_irq();
    test_oneshot_retrigger();
    test_tick_zero_divisor();

    if (failures) {
        fprintf(stderr, "test_pit: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_pit: all %d checks passed\n", checks);
    return 0;
}
