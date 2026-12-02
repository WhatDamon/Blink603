#include "gameport.h"

enum {
    ADC_CONTROL = 0x360,
    ADC_STATUS = 0x361,
    ADC_RESULT_LOW = 0x362,
    ADC_RESULT_HIGH = 0x363,
    MUX_LOW = 0x36e,
    MUX_HIGH = 0x36f,
    BUTTONS = 0x397,

    ADC_DONE = 0x08,
    ADC_UNIPOLAR = 0x08,
    ADC_MIDPOINT = 0x800,
    ADC_FULL_SCALE = 0xfff,
    ADC_CONVERSION_US = 15,
};

void gameport_reset(gameport_dev *dev)
{
    *dev = (gameport_dev){.buttons = 0xff};
}

int gameport_read(gameport_dev *dev, uint16_t port, uint8_t *out)
{
    switch (port) {
    case ADC_CONTROL:     *out = dev->control; break;
    case ADC_STATUS:      *out = dev->done ? ADC_DONE : 0; break;
    case ADC_RESULT_LOW:  *out = (uint8_t)dev->result; break;
    case ADC_RESULT_HIGH: *out = (uint8_t)(dev->result >> 8); break;
    case MUX_LOW:         *out = (uint8_t)dev->mux; break;
    case MUX_HIGH:        *out = (uint8_t)(dev->mux >> 8); break;
    case BUTTONS:         *out = dev->buttons; break;
    default: return 0;
    }
    return 1;
}

int gameport_write(gameport_dev *dev, uint16_t port, uint8_t value,
                   uint32_t clock_hz)
{
    switch (port) {
    case ADC_CONTROL: {
        /* The transfer and conversion take about 15 us on the I/O card. */
        const uint32_t delay =
            (uint32_t)(((uint64_t)clock_hz * ADC_CONVERSION_US + 999999u) / 1000000u);
        dev->control = value;
        dev->done = 0;
        dev->clocks_remaining = delay ? delay : 1;
        break;
    }
    case MUX_LOW:
        dev->mux = (uint16_t)((dev->mux & 0xff00u) | value);
        break;
    case MUX_HIGH:
        dev->mux = (uint16_t)((dev->mux & 0x00ffu) | ((unsigned)value << 8));
        break;
    case ADC_STATUS:
    case ADC_RESULT_LOW:
    case ADC_RESULT_HIGH:
    case BUTTONS:
        break;
    default:
        return 0;
    }
    return 1;
}

void gameport_set_stick(gameport_dev *dev, unsigned stick,
                        int16_t x, int16_t y, unsigned buttons)
{
    static const uint8_t button_bits[][2] = {
        {0x01, 0x08}, {0x02, 0x04}, {0x10, 0x80}, {0x20, 0x40},
    };
    if (stick >= sizeof button_bits / sizeof button_bits[0])
        return;

    dev->axes[stick][0] = x;
    dev->axes[stick][1] = y;
    dev->buttons |= button_bits[stick][0] | button_bits[stick][1];
    if (buttons & 1u)
        dev->buttons &= (uint8_t)~button_bits[stick][0];
    if (buttons & 2u)
        dev->buttons &= (uint8_t)~button_bits[stick][1];
}

void gameport_tick(gameport_dev *dev, uint32_t clocks)
{
    if (!dev->clocks_remaining)
        return;
    if (clocks < dev->clocks_remaining) {
        dev->clocks_remaining -= clocks;
        return;
    }

    /* The MAX186 single-ended channel number uses SEL2 as its low bit. */
    const unsigned select = (dev->control >> 4) & 7u;
    const unsigned channel = ((select & 3u) << 1) | (select >> 2);
    unsigned sample = ADC_MIDPOINT;
    if (channel == 4 || channel == 5) {
        /* Bits 1:0 of the high mux byte select X/Y of either stick on the port. */
        const unsigned mux = (dev->mux >> 8) & 3u;
        const unsigned stick = (channel - 4u) * 2u + (mux >> 1);
        const int32_t axis = dev->axes[stick][mux & 1u];
        sample = (unsigned)(axis + 32768) >> 4;
    } else if (channel == 6) {
        sample = ADC_FULL_SCALE; /* I/O-card revision 5 sense input. */
    }
    if (!(dev->control & ADC_UNIPOLAR))
        sample ^= ADC_MIDPOINT; /* Offset binary to 12-bit two's complement. */

    dev->result = (uint16_t)sample;
    dev->clocks_remaining = 0;
    dev->done = 1;
}
