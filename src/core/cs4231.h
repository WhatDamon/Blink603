/* Crystal CS4231 ISA audio codec. Offsets 0-2 expose index, data, and
 * status, respectively. Reset selects index 0x40 and a rate of 8000 Hz. */
#ifndef BEBUS_CS4231_H
#define BEBUS_CS4231_H

#include <stdint.h>
#include <stdatomic.h>

/* The BeBox decodes this window at 0x830 instead of the usual ISA 0x530. */
#define CS4231_BASE       0x0830u
#define CS4231_PORT_COUNT 4u

#define CS4231_REG_COUNT  32u
#define CS4231_TIMER_QUANTUM 1000u

typedef struct {
    uint8_t  index;
    uint8_t  regs[CS4231_REG_COUNT];
    _Atomic uint32_t rate;
    uint32_t play_count;
    uint32_t timer_elapsed, timer_remainder;
    uint16_t capture_count;
    uint32_t frames;
    uint32_t audible_frame;         /* Last non-silent DAC output, or zero. */
    uint32_t underruns;
    int      irq;
    uint8_t  last_byte;             /* Most recent DMA byte, for diagnostics. */

    uint64_t clk_accum;             /* Fractional sample time in CPU clock units. */
    uint32_t queued;                /* Samples due but not yet consumed. */
    uint8_t pcm[5];
    unsigned pcm_count;
    uint32_t played;

    /* Interleaved stereo ring with monotonically increasing read/write cursors. */
    int16_t  ring[32768u * 2u];
    _Atomic uint32_t ring_wr;
    _Atomic uint32_t ring_rd;
    uint32_t ring_phase;            /* Fractional phase for 16.16 resampling. */
    int      ring_started;          /* Set after the startup watermark is reached. */
    uint32_t ring_underruns;        /* Underruns on the output side. */
} cs4231_dev;

void cs4231_reset(cs4231_dev *c);

int cs4231_claims(uint16_t port);
int cs4231_io_write(cs4231_dev *c, uint16_t port, uint8_t val);
int cs4231_io_read(cs4231_dev *c, uint16_t port, uint8_t *out);
uint32_t cs4231_timer_deadline(const cs4231_dev *c, uint32_t clock_hz);
int cs4231_timer_advance(cs4231_dev *c, uint32_t clocks, uint32_t clock_hz);

/* Advance the sample clock and return the number of samples added.
 * The machine layer handles DMA and calls cs4231_take after consuming samples. */
uint32_t cs4231_tick(cs4231_dev *c, uint64_t clocks, uint32_t clock_hz);
void     cs4231_take(cs4231_dev *c, uint32_t n);
unsigned cs4231_frame_bytes(const cs4231_dev *c);
void cs4231_play_frame(cs4231_dev *c);
unsigned cs4231_capture_silence(const cs4231_dev *c, uint8_t *sample);
void cs4231_capture_frame_done(cs4231_dev *c);

void     cs4231_put_frame(cs4231_dev *c, int16_t left, int16_t right);
uint32_t cs4231_ring_avail(const cs4231_dev *c);
int cs4231_output_active(const cs4231_dev *c);

/* Fill an interleaved stereo stream at host_rate. Return the number of
 * frames written. */
uint32_t cs4231_fill_s16_stereo(cs4231_dev *c, int16_t *stream,
                                uint32_t frames, uint32_t host_rate);

/* Decode one DMA sample in the current format. Set *used to the bytes
 * consumed, or return 0 with *used = 0 if the buffer is too short. */
int16_t cs4231_decode_sample(const cs4231_dev *c, const uint8_t *bytes,
                             uint32_t nbytes, uint32_t *used);

#endif /* BEBUS_CS4231_H */
