#include "core/rtc.h"

#include <string.h>
#include <time.h>

void rtc_reset(rtc_dev *r)
{
    memset(r, 0, sizeof(*r));
    r->reg[RTC_REG_STAT_A] = 0x26;
    r->reg[RTC_REG_STAT_B] = 0x02;
    r->reg[RTC_REG_STAT_D] = 0x80;
}

int rtc_claims(uint16_t port)
{
    return port >= RTC_INDEX_PORT && port <= 0x77u;
}

static uint8_t calendar_value(unsigned value, int binary)
{
    return binary ? (uint8_t)value : (uint8_t)((value / 10) * 16 + value % 10);
}

static void refresh_calendar(rtc_dev *r)
{
    const unsigned mode = r->reg[RTC_REG_STAT_B];
    if (mode & 0x80) return;

    const time_t now = r->use_fixed_calendar ? r->fixed_calendar : time(NULL);
    struct tm local;
    if (!localtime_r(&now, &local)) return;
    const int binary = (mode & 4) != 0;
    unsigned hour = (unsigned)local.tm_hour;
    unsigned pm = 0;
    if (!(mode & 2)) {
        pm = hour >= 12 ? 0x80 : 0;
        hour %= 12;
        if (hour == 0) hour = 12;
    }
    r->reg[RTC_REG_SEC] = calendar_value((unsigned)local.tm_sec, binary);
    r->reg[RTC_REG_MIN] = calendar_value((unsigned)local.tm_min, binary);
    r->reg[RTC_REG_HOUR] = calendar_value(hour, binary) | pm;
    r->reg[RTC_REG_WDAY] = calendar_value((unsigned)local.tm_wday + 1, binary);
    r->reg[RTC_REG_MDAY] = calendar_value((unsigned)local.tm_mday, binary);
    r->reg[RTC_REG_MON] = calendar_value((unsigned)local.tm_mon + 1, binary);
    r->reg[RTC_REG_YEAR] = calendar_value((unsigned)local.tm_year % 100, binary);
}

static void update_irq(rtc_dev *r)
{
    const uint8_t flags = r->reg[RTC_REG_STAT_C] & 0x7f;
    r->reg[RTC_REG_STAT_C] = flags | ((flags & r->reg[RTC_REG_STAT_B] & 0x70) ? 0x80 : 0);
}

int rtc_irq(const rtc_dev *r)
{
    return (r->reg[RTC_REG_STAT_C] & 0x80) != 0;
}

/* Service the RTC once per 1000 CPU clocks. Polling the calendar
 * reads host local time, while status flags use the emulated clock. */
void rtc_advance(rtc_dev *r, uint32_t clocks, uint32_t clock_hz)
{
    const uint64_t elapsed = (uint64_t)r->clock_remainder + clocks;
    r->clock_remainder = elapsed % RTC_TICK_CLOCKS;
    const uint64_t ticks = elapsed - r->clock_remainder;
    if (!ticks || !clock_hz) return;

    const uint64_t update = r->update_clocks + ticks;
    r->update_clocks = update % clock_hz;
    if (update >= clock_hz) r->reg[RTC_REG_STAT_C] |= 0x10;

    unsigned rate = r->reg[RTC_REG_STAT_A] & 15;
    if (rate) {
        if (rate < 3) rate += 7;
        const uint64_t period = ((uint64_t)clock_hz << (rate - 1)) >> 15;
        const uint64_t periodic = r->periodic_clocks + ticks;
        if (period) {
            r->periodic_clocks = periodic % period;
            if (periodic >= period) r->reg[RTC_REG_STAT_C] |= 0x40;
        }
    }
    update_irq(r);
}

int rtc_io_write(rtc_dev *r, uint16_t port, uint8_t val)
{
    if (!r || !rtc_claims(port)) return 0;
    if (!(port & 1)) {
        r->index = val & 0x7f;
        return 1;
    }

    r->writes++;
    switch (r->index) {
    case RTC_REG_STAT_A:
        r->reg[RTC_REG_STAT_A] = (r->reg[RTC_REG_STAT_A] & 0x80) | (val & 0x7f);
        break;
    case RTC_REG_STAT_B:
        r->reg[RTC_REG_STAT_B] = val;
        update_irq(r);
        break;
    default:
        if (r->index >= RTC_NVRAM_OFFSET) r->reg[r->index] = val;
        break;
    }
    return 1;
}

int rtc_io_read(rtc_dev *r, uint16_t port, uint8_t *out)
{
    if (!r || !out || !rtc_claims(port)) return 0;
    if (!(port & 1)) {
        *out = r->index;
        return 1;
    }

    r->reads++;
    if (r->index == RTC_REG_STAT_A) r->reg[RTC_REG_STAT_A] ^= 0x80;
    if (r->index < RTC_REG_STAT_A) refresh_calendar(r);
    *out = r->reg[r->index];
    if (r->index == RTC_REG_STAT_C) r->reg[RTC_REG_STAT_C] = 0;
    return 1;
}
