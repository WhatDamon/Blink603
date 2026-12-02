/* MC146818A register interface. */
#ifndef BEBEX_CORE_RTC_H
#define BEBEX_CORE_RTC_H

#include <stdint.h>
#include <time.h>

#define RTC_INDEX_PORT   0x70u
#define RTC_DATA_PORT    0x71u
#define RTC_REG_COUNT    128
#define RTC_NVRAM_OFFSET 0x0eu
#define RTC_NVRAM_SIZE   (RTC_REG_COUNT - RTC_NVRAM_OFFSET)
#define RTC_TICK_CLOCKS  1000u

#define RTC_REG_SEC      0x00
#define RTC_REG_MIN      0x02
#define RTC_REG_HOUR     0x04
#define RTC_REG_WDAY     0x06
#define RTC_REG_MDAY     0x07
#define RTC_REG_MON      0x08
#define RTC_REG_YEAR     0x09
#define RTC_REG_STAT_A   0x0a
#define RTC_REG_STAT_B   0x0b
#define RTC_REG_STAT_C   0x0c
#define RTC_REG_STAT_D   0x0d

typedef struct {
    uint8_t  index;
    uint8_t  reg[RTC_REG_COUNT];
    time_t fixed_calendar;
    int use_fixed_calendar;
    uint32_t clock_remainder;
    uint64_t update_clocks, periodic_clocks;
    uint32_t writes;
    uint32_t reads;
} rtc_dev;

/* Restore power-on defaults. */
void rtc_reset(rtc_dev *r);
int  rtc_irq(const rtc_dev *r);
void rtc_advance(rtc_dev *r, uint32_t clocks, uint32_t clock_hz);

int  rtc_claims(uint16_t port);

/* Port accesses return 1 when claimed. */
int  rtc_io_write(rtc_dev *r, uint16_t port, uint8_t val);

int  rtc_io_read(rtc_dev *r, uint16_t port, uint8_t *out);

#endif /* BEBEX_CORE_RTC_H */
