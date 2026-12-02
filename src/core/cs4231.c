#include "core/cs4231.h"
#include <math.h>
#include <string.h>

/* Codec register defaults at reset. */
static const uint8_t k_reset_regs[CS4231_REG_COUNT] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x80,
    0x00, 0x08, 0x00, 0x00, 0x8a, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0xa0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

void cs4231_reset(cs4231_dev *c)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
    c->index      = 0x40;
    atomic_init(&c->ring_wr, 0);
    atomic_init(&c->ring_rd, 0);
    atomic_init(&c->rate, 8000);
    memcpy(c->regs, k_reset_regs, sizeof c->regs);
}

int cs4231_claims(uint16_t port)
{
    return port >= CS4231_BASE && port < (uint16_t)(CS4231_BASE + CS4231_PORT_COUNT);
}

static void update_irq(cs4231_dev *c)
{
    c->irq = (c->regs[10] & 2) && (c->regs[24] & 0x70);
}

static uint32_t timer_period(const cs4231_dev *c, uint32_t clock_hz)
{
    if (!(c->regs[16] & 0x40)) return 0;
    const unsigned count = (unsigned)c->regs[21] << 8 | c->regs[20];
    return (uint32_t)((uint64_t)count * clock_hz / 100000u);
}

uint32_t cs4231_timer_deadline(const cs4231_dev *c, uint32_t clock_hz)
{
    const uint32_t period = timer_period(c, clock_hz);
    if (!period) return UINT32_MAX;
    const uint32_t remaining = period > c->timer_elapsed ? period - c->timer_elapsed : 1;
    const uint32_t ticks = (remaining - 1) / CS4231_TIMER_QUANTUM + 1;
    return ticks * CS4231_TIMER_QUANTUM - c->timer_remainder;
}

int cs4231_timer_advance(cs4231_dev *c, uint32_t clocks, uint32_t clock_hz)
{
    const uint64_t elapsed = (uint64_t)c->timer_remainder + clocks;
    c->timer_remainder = (uint32_t)(elapsed % CS4231_TIMER_QUANTUM);
    if (elapsed < CS4231_TIMER_QUANTUM) return 0;
    const uint32_t period = timer_period(c, clock_hz);
    if (!period) return 0;
    const uint64_t timer = (uint64_t)c->timer_elapsed + elapsed - c->timer_remainder;
    if (timer < period) {
        c->timer_elapsed = (uint32_t)timer;
        return 0;
    }
    c->timer_elapsed = (uint32_t)(timer % period);
    c->regs[24] |= 0x40;
    update_irq(c);
    return 1;
}

static uint32_t playback_base(const cs4231_dev *c)
{
    return ((uint32_t)c->regs[14] << 8) | c->regs[15];
}

static uint16_t capture_base(const cs4231_dev *c)
{
    return (uint16_t)((uint16_t)c->regs[30] << 8 | c->regs[31]);
}

int cs4231_io_write(cs4231_dev *c, uint16_t port, uint8_t val)
{
    if (!c || !cs4231_claims(port)) return 0;

    switch (port - CS4231_BASE) {
    case 0:
        c->index = val & 0x7f;
        return 1;
    case 1: {
        /* Mode 1 masks the register index to four bits. Register 12 bit 6
         * selects mode 2 and exposes the fifth bit. */
        const unsigned mask =
            (unsigned)((((c->regs[12] & 0x40u) | 0x3cu) >> 2) & 0x1fu);
        const unsigned idx = c->index & mask;
        if (idx >= CS4231_REG_COUNT) return 1;

        /* Register 12 accepts writes to bit 6 only. */
        if (idx == 0x0c) {
            c->regs[12] = (uint8_t)(((c->regs[12] ^ val) & 0x40u) ^ c->regs[12]);
            return 1;
        }

        /* Registers 0x0b and 0x19 ignore writes. */
        if (idx == 0x0b || idx == 0x19) {
            c->regs[idx] = (uint8_t)0;
            return 1;
        }

        if (idx == 14) {
            c->regs[14] = val;
            c->play_count = playback_base(c);
            return 1;
        }
        if (idx == 30) {
            c->regs[30] = val;
            c->capture_count = capture_base(c);
            return 1;
        }
        if (idx == 9) {
            if ((val & 1) && !(c->regs[9] & 1)) {
                c->play_count = playback_base(c);
                c->queued = c->pcm_count = 0;
            }
            if ((val & 2) && !(c->regs[9] & 2)) c->capture_count = capture_base(c);
            c->regs[9] = val;
            return 1;
        }
        if (idx == 10 || idx == 24) {
            if (idx == 10) c->regs[10] = val;
            else c->regs[24] &= val | 0x8f;
            update_irq(c);
            return 1;
        }

        c->regs[idx] = val;

        /* The format register selects the crystal and divisor. For example,
         * 0xa5 selects 16934400 / 896 = 18900 Hz. */
        if (idx == 8) {
            static const uint32_t kA[4] = {
                24576000u, 16934400u, 100666368u, 50332544u
            };
            static const uint16_t kB[16] = {
                3072, 1536, 896, 768, 448, 384, 512, 2560,
                513, 513, 1026, 513, 513, 513, 1026, 1026
            };
            const uint32_t den = kB[(val >> 1) & 7u];
            if (den) c->rate = kA[val & 1u] / den;
        }
        return 1;
    }
    case 2:
        c->regs[24] &= 0x8f;
        update_irq(c);
        return 1;
    default:
        return 1;
    }
}

int cs4231_io_read(cs4231_dev *c, uint16_t port, uint8_t *out)
{
    if (!c || !out || !cs4231_claims(port)) return 0;

    switch (port - CS4231_BASE) {
    case 0:
        *out = c->index;
        return 1;
    case 1:
        *out = c->regs[c->index & ((c->regs[12] & 0x40) ? 31u : 15u)];
        return 1;
    case 2:
        *out = (c->regs[24] & 0x70) ? 0x03u : 0x02u;
        return 1;
    default:
        *out = 0x80;
        return 1;
    }
}

/* Accumulate samples in CPU clock units. Cap the pending queue at 4096
 * and count excess samples as underruns. */
uint32_t cs4231_tick(cs4231_dev *c, uint64_t clocks, uint32_t clock_hz)
{
    if (!c || clock_hz == 0 || c->rate == 0 || clocks == 0) return 0;

    /* Carry the fractional sample period across calls. */
    c->clk_accum += clocks * (uint64_t)c->rate;
    const uint64_t due = c->clk_accum / (uint64_t)clock_hz;
    c->clk_accum %= (uint64_t)clock_hz;

    if (due == 0) return 0;

    const uint32_t room = (c->queued < 0x1000u) ? (0x1000u - c->queued) : 0u;
    uint32_t added = (due > room) ? room : (uint32_t)due;

    if (due > added) c->underruns += (uint32_t)(due - added);

    c->queued += added;
    return added;
}

void cs4231_take(cs4231_dev *c, uint32_t n)
{
    if (!c) return;
    if (n > c->queued) n = c->queued;
    c->queued -= n;
    c->played += n;
}

static unsigned frame_bytes(uint8_t format)
{
    static const uint8_t sample_bytes[] = {1, 1, 2, 1, 1, 1, 2, 2};
    return sample_bytes[format >> 5] << ((format >> 4) & 1);
}

unsigned cs4231_frame_bytes(const cs4231_dev *c)
{
    return frame_bytes(c->regs[8]);
}

unsigned cs4231_capture_silence(const cs4231_dev *c, uint8_t *sample)
{
    static const uint8_t silence[] = {0x80, 0xff, 0, 0xd5, 0, 0, 0, 0};
    const uint8_t format = c->regs[28] ? c->regs[28] : c->regs[8];
    *sample = silence[format >> 5];
    return frame_bytes(format);
}

void cs4231_capture_frame_done(cs4231_dev *c)
{
    if (c->capture_count) {
        c->capture_count--;
    } else {
        c->capture_count = capture_base(c);
        c->regs[24] |= 0x20;
        update_irq(c);
    }
}

static int16_t output_level(int16_t sample, uint8_t control)
{
    if (control & 0x80) return 0;
    if (!(control & 0x3f)) return sample;
    const int gain = (int)(65536.0 * pow(10.0, -0.075 * (control & 0x3f)));
    return (int16_t)(((int32_t)sample * gain) >> 16);
}

void cs4231_play_frame(cs4231_dev *c)
{
    const unsigned bytes = cs4231_frame_bytes(c);
    if (c->pcm_count < bytes) return;
    uint32_t used;
    const int16_t left = cs4231_decode_sample(c, c->pcm, bytes, &used);
    const int16_t right = (c->regs[8] & 0x10)
                        ? cs4231_decode_sample(c, c->pcm + used, bytes - used, NULL) : left;
    c->last_byte = c->pcm[0];
    const int16_t dac_left = output_level(left, c->regs[6]);
    const int16_t dac_right = output_level(right, c->regs[7]);
    cs4231_put_frame(c, dac_left, dac_right);
    c->pcm_count -= bytes;
    memmove(c->pcm, c->pcm + bytes, c->pcm_count);
    c->frames++;
    if (dac_left || dac_right) c->audible_frame = c->frames;
    cs4231_take(c, 1);
    if (c->play_count) {
        c->play_count--;
    } else {
        c->play_count = playback_base(c);
        c->regs[24] |= 0x10;
        update_irq(c);
    }
}

int cs4231_output_active(const cs4231_dev *c)
{
    const uint32_t rate = atomic_load_explicit(&c->rate, memory_order_relaxed);
    return (c->regs[9] & 0x41) == 1 && c->audible_frame &&
           c->frames - c->audible_frame < 2 * rate;
}

/* Interpolate adjacent frames using a 16.16 phase step. Wait for rate/16
 * frames before starting, output silence when fewer than two are ready,
 * and drop the backlog to rate/8 when it grows past rate/2. */

void cs4231_put_frame(cs4231_dev *c, int16_t left, int16_t right)
{
    if (!c) return;
    const uint32_t write = atomic_load_explicit(&c->ring_wr, memory_order_relaxed);
    const uint32_t read = atomic_load_explicit(&c->ring_rd, memory_order_acquire);
    if (write - read >= 32768u) return;
    const uint32_t offset = (write & 0x7fffu) * 2;
    c->ring[offset] = left;
    c->ring[offset + 1] = right;
    atomic_store_explicit(&c->ring_wr, write + 1, memory_order_release);
}

uint32_t cs4231_ring_avail(const cs4231_dev *c)
{
    if (!c) return 0;
    const uint32_t read = atomic_load_explicit(&c->ring_rd, memory_order_acquire);
    const uint32_t write = atomic_load_explicit(&c->ring_wr, memory_order_acquire);
    return write - read;
}

uint32_t cs4231_fill_s16_stereo(cs4231_dev *c, int16_t *stream,
                                uint32_t frames, uint32_t host_rate)
{
    if (!c || !stream || !frames || !host_rate) return 0;
    const uint32_t rate = atomic_load_explicit(&c->rate, memory_order_relaxed);
    const uint64_t step = ((uint64_t)rate << 16) / host_rate;
    const uint32_t write = atomic_load_explicit(&c->ring_wr, memory_order_acquire);
    uint32_t read = atomic_load_explicit(&c->ring_rd, memory_order_relaxed);
    const uint32_t available = write - read;
    uint32_t produced = 0;
    if (available >= 2 && (c->ring_started || available >= rate / 16)) {
        c->ring_started = 1;
        while (produced < frames && write - read >= 2) {
            const uint32_t current = (read & 0x7fff) * 2;
            const uint32_t next = ((read + 1) & 0x7fff) * 2;
            for (unsigned channel = 0; channel < 2; channel++) {
                const int32_t a = c->ring[current + channel], b = c->ring[next + channel];
                stream[(size_t)produced * 2 + channel] =
                    (int16_t)(a + (((int64_t)(b - a) * c->ring_phase) >> 16));
            }
            const uint64_t phase = step + c->ring_phase;
            const uint64_t advance = phase >> 16;
            const uint32_t remaining = write - read;
            read += advance < remaining ? (uint32_t)advance : remaining;
            c->ring_phase = (uint32_t)phase & 0xffff;
            if (write - read > rate / 2 && rate / 8 >= 2) read = write - rate / 8;
            produced++;
        }
        atomic_store_explicit(&c->ring_rd, read, memory_order_release);
    }
    if (produced < frames) {
        memset(stream + (size_t)produced * 2, 0, (size_t)(frames - produced) * 2 * sizeof *stream);
        if (write - read < 2) {
            c->ring_started = 0;
            c->ring_underruns++;
        }
    }
    return produced;
}

/* Decode the native PCM and G.711 formats selected by register 8 bits 7:5. */

static int16_t mulaw_decode(uint8_t u)
{
    u = (uint8_t)~u;
    const int sign = u & 0x80;
    const int exp  = (u >> 4) & 0x07;
    const int mant = u & 0x0f;
    int t = ((mant << 3) + 0x84) << exp;
    t -= 0x84;
    return (int16_t)(sign ? -t : t);
}

static int16_t alaw_decode(uint8_t a)
{
    a ^= 0x55;
    const int sign = a & 0x80;
    const int exp  = (a >> 4) & 0x07;
    const int mant = a & 0x0f;
    int t;
    if (exp == 0) t = (mant << 4) + 8;
    else          t = ((mant << 4) + 0x108) << (exp - 1);
    return (int16_t)(sign ? t : -t);
}

int16_t cs4231_decode_sample(const cs4231_dev *c, const uint8_t *bytes,
                             uint32_t nbytes, uint32_t *used)
{
    if (used) *used = 0;
    if (!c || !bytes) return 0;

    const uint32_t fmt   = (c->regs[8] >> 5) & 0x07u;
    const uint32_t pan   = (c->regs[8] >> 4) & 0x01u;
    /* Sample widths follow the original codec model. */
    static const uint8_t k_bytes[16] = {
        0x01, 0x02, 0x01, 0x02, 0x02, 0x04, 0x01, 0x02,
        0x01, 0x02, 0x01, 0x02, 0x02, 0x04, 0x02, 0x04
    };
    const uint32_t need = (uint32_t)k_bytes[fmt * 2u + pan] >> pan;
    if (need == 0 || nbytes < need) return 0;

    int16_t v;
    switch (fmt) {
    case 0: v = (int16_t)((bytes[0] - 0x80) * 0x100); break;
    case 1: v = mulaw_decode(bytes[0]); break;
    case 2: v = (int16_t)(bytes[0] | ((uint16_t)bytes[1] << 8)); break;
    case 3: v = alaw_decode(bytes[0]); break;
    case 6: v = (int16_t)(((uint16_t)bytes[0] << 8) | bytes[1]); break;
    default: v = 0; break;
    }
    if (used) *used = need;
    return v;
}
