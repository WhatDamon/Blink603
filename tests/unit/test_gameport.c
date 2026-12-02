#include "core/gameport.h"

#include <stdio.h>
#include <string.h>

static unsigned failures;

#define CHECK(condition) do {                                        \
    if (!(condition)) {                                               \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        failures++;                                                  \
    }                                                                \
} while (0)

static uint8_t read_port(gameport_dev *dev, uint16_t port)
{
    uint8_t value = 0;
    CHECK(gameport_read(dev, port, &value) == 1);
    return value;
}

static unsigned read_result(gameport_dev *dev)
{
    const unsigned low = read_port(dev, 0x362);
    const unsigned high = read_port(dev, 0x363);
    return low | (high << 8);
}

static unsigned convert(gameport_dev *dev, uint8_t control)
{
    CHECK(gameport_write(dev, 0x360, control, 1000000) == 1);
    gameport_tick(dev, 15);
    CHECK(read_port(dev, 0x361) == 0x08);
    return read_result(dev);
}

static void test_ports_and_reset(void)
{
    gameport_dev dev;
    memset(&dev, 0xff, sizeof dev);
    gameport_reset(&dev);

    CHECK(read_port(&dev, 0x360) == 0);
    CHECK(read_port(&dev, 0x361) == 0);
    CHECK(read_result(&dev) == 0);
    CHECK(read_port(&dev, 0x36e) == 0);
    CHECK(read_port(&dev, 0x36f) == 0);
    CHECK(read_port(&dev, 0x397) == 0xff);

    uint8_t value = 0xa5;
    CHECK(gameport_read(&dev, 0x364, &value) == 0);
    CHECK(value == 0xa5);
    CHECK(gameport_write(&dev, 0x396, 0xff, 1000000) == 0);

    CHECK(gameport_write(&dev, 0x36f, 0xa1, 1000000) == 1);
    CHECK(gameport_write(&dev, 0x36e, 0xa5, 1000000) == 1);
    CHECK(read_port(&dev, 0x36f) == 0xa1);
    CHECK(read_port(&dev, 0x36e) == 0xa5);
    CHECK(convert(&dev, 0xae) == 0x800);
    CHECK(convert(&dev, 0xbe) == 0xfff); /* Revision 5 sense channel. */
    CHECK(convert(&dev, 0x8e) == 0x800); /* Unmodelled fixed input. */

    CHECK(gameport_write(&dev, 0x361, 0xff, 1000000) == 1);
    CHECK(gameport_write(&dev, 0x362, 0xff, 1000000) == 1);
    CHECK(gameport_write(&dev, 0x363, 0xff, 1000000) == 1);
    CHECK(gameport_write(&dev, 0x397, 0x00, 1000000) == 1);
    CHECK(read_port(&dev, 0x361) == 0x08);
    CHECK(read_result(&dev) == 0x800);
    CHECK(read_port(&dev, 0x397) == 0xff);

    gameport_set_stick(&dev, 0, INT16_MIN, INT16_MAX, 3);
    CHECK(gameport_write(&dev, 0x360, 0xae, 1000000) == 1);
    gameport_tick(&dev, 14);
    gameport_reset(&dev);
    gameport_tick(&dev, UINT32_MAX);
    CHECK(read_port(&dev, 0x360) == 0);
    CHECK(read_port(&dev, 0x361) == 0);
    CHECK(read_result(&dev) == 0);
    CHECK(read_port(&dev, 0x36e) == 0);
    CHECK(read_port(&dev, 0x36f) == 0);
    CHECK(read_port(&dev, 0x397) == 0xff);
    CHECK(convert(&dev, 0xae) == 0x800);
}

static void test_axis_mux_and_format(void)
{
    gameport_dev dev;
    gameport_reset(&dev);
    gameport_set_stick(&dev, 0, INT16_MIN, -16384, 0);
    gameport_set_stick(&dev, 1, -16, 0, 0);
    gameport_set_stick(&dev, 2, 16, 8192, 0);
    gameport_set_stick(&dev, 3, 16384, INT16_MAX, 0);
    gameport_set_stick(&dev, 4, INT16_MIN, INT16_MIN, 3);

    const unsigned expected[2][4] = {
        {0x000, 0x400, 0x7ff, 0x800},
        {0x801, 0xa00, 0xc00, 0xfff},
    };
    CHECK(gameport_write(&dev, 0x36e, 0xff, 1000000) == 1);
    for (unsigned select = 0; select < 4; select++) {
        CHECK(gameport_write(&dev, 0x36f, (uint8_t)(0xfcu | select), 1000000) == 1);
        CHECK(convert(&dev, 0xae) == expected[0][select]); /* ADC channel 4. */
        CHECK(convert(&dev, 0xee) == expected[1][select]); /* ADC channel 5. */
    }
    CHECK(gameport_write(&dev, 0x36f, 0, 1000000) == 1);
    CHECK(convert(&dev, 0xa6) == 0x800); /* Bipolar negative endpoint. */
    CHECK(gameport_write(&dev, 0x36f, 3, 1000000) == 1);
    CHECK(convert(&dev, 0xa6) == 0x000); /* Bipolar center. */
    CHECK(convert(&dev, 0xe6) == 0x7ff); /* Bipolar positive endpoint. */
}

static void test_active_low_buttons(void)
{
    gameport_dev dev;
    gameport_reset(&dev);
    const uint8_t button1[] = {0x01, 0x02, 0x10, 0x20};
    const uint8_t button2[] = {0x08, 0x04, 0x80, 0x40};

    for (unsigned stick = 0; stick < 4; stick++) {
        gameport_set_stick(&dev, stick, 0, 0, 1);
        CHECK(read_port(&dev, 0x397) == (0xff ^ button1[stick]));
        gameport_set_stick(&dev, stick, 0, 0, 2);
        CHECK(read_port(&dev, 0x397) == (0xff ^ button2[stick]));
        gameport_set_stick(&dev, stick, 0, 0, 4); /* Unwired button. */
        CHECK(read_port(&dev, 0x397) == 0xff);
    }
    gameport_set_stick(&dev, 0, 0, 0, 1);
    gameport_set_stick(&dev, 3, 0, 0, 2);
    gameport_set_stick(&dev, 4, 0, 0, 3);
    CHECK(read_port(&dev, 0x397) == 0xbe);
    gameport_set_stick(&dev, 0, 0, 0, 0);
    CHECK(read_port(&dev, 0x397) == 0xbf);
}

static void test_conversion_clock_and_restart(void)
{
    gameport_dev dev;
    gameport_reset(&dev);
    gameport_set_stick(&dev, 0, INT16_MIN, INT16_MAX, 0);
    CHECK(convert(&dev, 0x8e) == 0x800);

    CHECK(gameport_write(&dev, 0x360, 0xae, 66666666) == 1);
    CHECK(read_port(&dev, 0x360) == 0xae);
    CHECK(read_port(&dev, 0x361) == 0);
    CHECK(read_result(&dev) == 0x800);
    gameport_tick(&dev, 999);
    CHECK(read_port(&dev, 0x361) == 0);
    gameport_tick(&dev, 1);
    CHECK(read_port(&dev, 0x361) == 0x08);
    CHECK(read_result(&dev) == 0x000);

    CHECK(gameport_write(&dev, 0x360, 0xae, 66666666) == 1);
    gameport_tick(&dev, 999);
    CHECK(gameport_write(&dev, 0x360, 0xae, 133333333) == 1);
    gameport_tick(&dev, 1000);
    CHECK(gameport_write(&dev, 0x36f, 1, 133333333) == 1);
    gameport_tick(&dev, 999);
    gameport_tick(&dev, 0);
    CHECK(read_port(&dev, 0x361) == 0);
    CHECK(read_result(&dev) == 0x000);
    gameport_tick(&dev, 1);
    CHECK(read_port(&dev, 0x361) == 0x08);
    CHECK(read_result(&dev) == 0xfff);

    gameport_set_stick(&dev, 0, 0, 0, 0);
    gameport_tick(&dev, UINT32_MAX);
    CHECK(read_port(&dev, 0x361) == 0x08);
    CHECK(read_result(&dev) == 0xfff);
}

int main(void)
{
    test_ports_and_reset();
    test_axis_mux_and_format();
    test_active_low_buttons();
    test_conversion_clock_and_restart();
    return failures != 0;
}
