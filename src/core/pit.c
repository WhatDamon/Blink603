#include "core/pit.h"

#include <string.h>

void pit_reset(pit_dev *p)
{
    memset(p, 0, sizeof(*p));
    p->ch[0].irq0 = 1;
    for (unsigned i = 0; i < 3; ++i) {
        p->ch[i].rw = PIT_LSB_MSB;
        p->ch[i].counter = p->ch[i].reload_ticks = 65536;
        p->ch[i].gate = 1;
    }
}

static void latch_count(pit_channel *c)
{
    if (c->count_latch) return;
    c->latched_count = (uint16_t)c->counter;
    c->count_latch = c->rw ? c->rw : PIT_LSB_MSB;
}

static uint8_t counter_status(const pit_channel *c)
{
    return (uint8_t)((c->output ? 0x80 : 0) | (c->loaded ? 0 : 0x40) |
                     (c->rw << 4) | (c->mode << 1) | c->bcd);
}

static void pit_write_cmd(pit_dev *p, uint8_t val)
{
    const unsigned ch = PIT_CH_SEL(val);
    p->initialized = 1;
    if (ch == 3) {
        for (unsigned i = 0; i < 3; ++i) {
            if (!(val & (2u << i))) continue;
            pit_channel *c = &p->ch[i];
            if (!(val & 0x10) && !c->status_latched) {
                c->latched_status = counter_status(c);
                c->status_latched = 1;
            }
            if (!(val & 0x20)) latch_count(c);
        }
        return;
    }

    pit_channel *c = &p->ch[ch];
    const unsigned access = (val >> 4) & 3u;
    if (access == PIT_LATCH) {
        latch_count(c);
        return;
    }
    c->cmd = val;
    c->rw = (uint8_t)access;
    c->mode = (val >> 1) & 7u;
    if (c->mode > 5) c->mode -= 4;
    c->bcd = val & 1;
    c->latch_lsb = 0;
    c->pending_lsb = 0;
    c->read_high = 0;
    c->loaded = 0;
    c->running = 0;
    c->terminal = 0;
    c->count_latch = 0;
    c->output = c->mode != PIT_MODE0;
}

static int periodic(const pit_channel *c)
{
    return c->mode == PIT_MODE2 || c->mode == PIT_MODE3;
}

void pit_set_gate2(pit_dev *p, int high)
{
    pit_channel *c = &p->ch[2];
    if (c->gate == (high != 0)) return;
    c->gate = high != 0;
    if (c->mode == PIT_MODE2) c->output = 1;
    if (high && (periodic(c) || c->mode == PIT_MODE1 || c->mode == PIT_MODE5)) {
        c->counter = c->reload_ticks;
        c->terminal = 0;
        if (c->mode == PIT_MODE1) c->output = 0;
        c->running = c->loaded;
    } else if (periodic(c) || c->mode == PIT_MODE0) {
        c->running = c->loaded && c->gate;
    }
}

static void load_count(pit_channel *c, uint16_t value)
{
    c->divisor = value;
    c->reload_ticks = value ? value : 65536;
    if (!c->loaded || !periodic(c)) {
        c->counter = c->reload_ticks;
        c->terminal = 0;
    }
    c->loaded = 1;
    c->running = c->gate || (!periodic(c) && c->mode != PIT_MODE0);
    if (c->mode == PIT_MODE0) c->output = 0;
}

static void pit_write_data(pit_channel *c, uint8_t val)
{
    switch (c->rw) {
    case PIT_LSB:
        load_count(c, val);
        break;
    case PIT_MSB:
        load_count(c, (uint16_t)val << 8);
        break;
    case PIT_LSB_MSB:
        if (!c->latch_lsb) {
            c->pending_lsb = val;
            c->latch_lsb = 1;
            if (c->mode == PIT_MODE0) c->output = 0;
        } else {
            load_count(c, (uint16_t)c->pending_lsb | (uint16_t)val << 8);
            c->latch_lsb = 0;
        }
        break;
    }
}

int pit_io_write(pit_dev *p, uint16_t port, uint8_t val)
{
    if (port < PIT_CH0_DATA || port >= 0x60) return 0;
    port = PIT_CH0_DATA | (port & 3);
    if (port == PIT_CMD) {
        pit_write_cmd(p, val);
        return 1;
    }
    pit_write_data(&p->ch[port - PIT_CH0_DATA], val);
    p->writes++;
    return 1;
}

int pit_io_read(pit_dev *p, uint16_t port, uint8_t *out)
{
    if (port < PIT_CH0_DATA || port >= 0x60) return 0;
    port = PIT_CH0_DATA | (port & 3);
    if (port == PIT_CMD) {
        *out = 0xff;
        return 1;
    }
    pit_channel *c = &p->ch[port - PIT_CH0_DATA];
    if (c->status_latched) {
        *out = c->latched_status;
        c->status_latched = 0;
    } else if (c->count_latch) {
        const unsigned select = c->count_latch;
        *out = (uint8_t)(c->latched_count >> (select == PIT_MSB ? 8 : 0));
        c->count_latch = select == PIT_LSB_MSB ? PIT_MSB : 0;
    } else {
        const int high = c->rw == PIT_MSB || (c->rw == PIT_LSB_MSB && c->read_high);
        *out = (uint8_t)((uint16_t)c->counter >> (high ? 8 : 0));
        if (c->rw == PIT_LSB_MSB) c->read_high = !c->read_high;
    }
    return 1;
}

int pit_tick(pit_dev *p, uint32_t n)
{
    if (!p || !n) return 0;
    p->ticks += n;
    int irq = 0;
    for (unsigned i = 0; i < 3; ++i) {
        pit_channel *c = &p->ch[i];
        if (!c->running) continue;
        if (!periodic(c)) {
            uint32_t remaining = n;
            if (!c->terminal && remaining >= c->counter) {
                remaining -= c->counter;
                c->counter = 65536;
                c->terminal = 1;
                c->output = 1;
                if (c->irq0) irq = 1;
            }
            /* Keep counting modulo 65536 after a one-shot expires. */
            c->counter = ((c->counter - remaining - 1) & 0xffffu) + 1;
        } else if (n < c->counter) {
            c->counter -= n;
        } else {
            c->counter = c->reload_ticks - (n - c->counter) % c->reload_ticks;
            if (c->irq0) irq = 1;
        }
        if (c->mode == PIT_MODE2) c->output = c->counter != 1;
        else if (c->mode == PIT_MODE3) c->output = c->counter > c->reload_ticks / 2;
    }
    return irq;
}
