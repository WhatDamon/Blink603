/* Intel 8254 PIT, three programmable counters. */

#ifndef BEBOX_PIT_H
#define BEBOX_PIT_H

#include <stdint.h>

#define PIT_CH0_DATA 0x40u
#define PIT_CH1_DATA 0x41u
#define PIT_CH2_DATA 0x42u
#define PIT_CMD      0x43u

/* Command bits 7:6 select a counter or the read-back command. */
#define PIT_CH_SEL(cmd) (((cmd) >> 6) & 3u)

typedef enum {
    PIT_LATCH   = 0,   /* Latch the current count. */
    PIT_LSB     = 1,   /* Low byte only. */
    PIT_MSB     = 2,   /* High byte only. */
    PIT_LSB_MSB = 3,   /* Low byte followed by high byte. */
} pit_rw;

typedef enum {
    PIT_MODE0 = 0,
    PIT_MODE1 = 1,
    PIT_MODE2 = 2,
    PIT_MODE3 = 3,
    PIT_MODE4 = 4,
    PIT_MODE5 = 5,
} pit_mode;

typedef struct {
    uint16_t divisor;
    uint32_t counter;      /* A divisor of zero encodes a count of 65536. */
    uint8_t  cmd;
    uint8_t  rw;
    uint8_t  mode;
    int      bcd;

    /* Low byte received. Waiting for the high byte. */
    int      latch_lsb;
    uint8_t  pending_lsb;

    uint16_t latched_count;
    uint8_t latched_status;
    uint8_t count_latch;  /* Pending byte selection, encoded as pit_rw. */
    uint8_t status_latched;
    uint8_t read_high;
    uint8_t loaded;
    uint8_t gate;
    uint8_t terminal;    /* One-shot terminal event already fired. */

    /* Channel 0 drives IRQ0. */
    int      irq0;

    int      running;
    int      output;
    uint32_t reload_ticks;
} pit_channel;

typedef struct {
    pit_channel ch[3];

    /* Before the first command, data writes use mode 0. */
    int         initialized;

    uint32_t    writes;

    uint64_t    ticks;
} pit_dev;

void pit_reset(pit_dev *p);

/* Port writes return 1 when claimed. */
int  pit_io_write(pit_dev *p, uint16_t port, uint8_t val);

/* Read a live or latched counter/status byte. Returns 1 on a PIT port. */
int pit_io_read(pit_dev *p, uint16_t port, uint8_t *out);

/* System control port 0x61 drives channel 2's GATE input. */
void pit_set_gate2(pit_dev *p, int high);

/* Advance the counters by PIT input ticks. Returns 1 if channel 0 fired. */
int pit_tick(pit_dev *p, uint32_t n);

#endif /* BEBOX_PIT_H */
