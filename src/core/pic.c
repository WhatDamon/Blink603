#include "core/pic.h"

#include <string.h>

void pic_reset(pic_pair *p)
{
    memset(p, 0, sizeof(*p));

    /* Reset masks both controllers and clears pending requests. */
    p->pic[0].imr = 0xff;
    p->pic[1].imr = 0xff;
}

static void pic_write_icw1(pic8259 *q, uint8_t val)
{
    q->icw1 = val;

    /* ICW1 restarts initialization and clears IMR. ICW2-ICW4 retain their
     * old values until the guest writes them again. */
    q->imr  = 0x00;
    q->init = 1;

    /* Single-chip mode bypasses cascade setup. */
    q->single = (val & 0x02u) ? 1 : 0;
}

/* Decode OCW2 using bits 7:5. */
static void pic_write_ocw2(pic8259 *q, uint8_t val)
{
    const unsigned cmd = (val >> 5) & 0x07u;

    switch (cmd) {
    case 0: /* Control priority rotation in auto-EOI mode. */
        break;
    case 1: /* Nonspecific EOI. */
        if (q->isr) {
            unsigned bit = 0;
            while (bit < 8 && !(q->isr & (1u << bit))) bit++;
            if (bit < 8) q->isr &= (uint8_t)~(1u << bit);
        }
        break;
    case 2: /* 0b010：NOP */
        break;
    case 3: /* Specific EOI. */
        q->isr &= (uint8_t)~(1u << (val & 0x07u));
        break;
    case 4: /* Clear automatic rotation. */
        break;
    case 5: /* Nonspecific EOI with rotation. */
        if (q->isr) {
            unsigned bit = 0;
            while (bit < 8 && !(q->isr & (1u << bit))) bit++;
            if (bit < 8) q->isr &= (uint8_t)~(1u << bit);
        }
        break;
    case 6: /* Set priority. */
        break;
    case 7: /* Specific EOI with rotation. */
        q->isr &= (uint8_t)~(1u << (val & 0x07u));
        break;
    }

}

static void pic_write_data(pic8259 *q, uint8_t val)
{
    /* Accept ICW2, then ICW3 and ICW4 as required by ICW1. */
    if (q->init > 0) {
        switch (q->init) {
        case 1:
            q->icw2 = val;
            q->vector_base = val & 0xf8u;
            break;
        case 2:
            q->icw3 = val;
            q->cascade = val;
            break;
        case 3:
            q->icw4 = val;
            q->auto_eoi = (val & 0x02u) ? 1 : 0;
            break;
        default:
            break;
        }

        q->init++;
        if (q->init > 3) q->init = 0;
        return;
    }

    /* Outside initialization, the data port writes IMR. */
    q->imr = val;
}

static unsigned pic_cascade_line(const pic8259 *master);

static uint8_t pic_requests(const pic8259 *q)
{
    uint8_t requests = q->irr & (uint8_t)~q->imr;
    if (q->isr) {
        const unsigned active = q->isr & -(unsigned)q->isr;
        requests &= (uint8_t)(active - 1);
    }
    return requests;
}

static void pic_update_outputs(pic_pair *p)
{
    pic8259 *master = &p->pic[0], *slave = &p->pic[1];
    const int slave_out = pic_requests(slave) != 0;
    if (slave_out != slave->out && !master->single) {
        const uint8_t cascade = (uint8_t)(1u << pic_cascade_line(master));
        if (slave_out) {
            master->lines |= cascade;
            master->irr |= cascade;
        } else {
            master->lines &= (uint8_t)~cascade;
            master->irr &= (uint8_t)~cascade;
        }
    }
    slave->out = slave_out;
    master->out = pic_requests(master) != 0;
}

int pic_io_write(pic_pair *p, uint16_t port, uint8_t val)
{
    pic8259 *q;
    int is_cmd;

    switch (port) {
    case PIC0_CMD:  q = &p->pic[0]; is_cmd = 1; break;
    case PIC0_DATA: q = &p->pic[0]; is_cmd = 0; break;
    case PIC1_CMD:  q = &p->pic[1]; is_cmd = 1; break;
    case PIC1_DATA: q = &p->pic[1]; is_cmd = 0; break;
    default:        return 0;
    }

    if (is_cmd) {
        if (val & 0x10u)
            pic_write_icw1(q, val);
        else
            pic_write_ocw2(q, val);
    } else {
        pic_write_data(q, val);
    }
    pic_update_outputs(p);
    return 1;
}

int pic_io_read(pic_pair *p, uint16_t port, uint8_t *out)
{
    pic8259 *q;

    switch (port) {
    case PIC0_CMD:  q = &p->pic[0]; *out = q->irr;  return 1;
    case PIC0_DATA: q = &p->pic[0]; *out = q->imr;  return 1;
    case PIC1_CMD:  q = &p->pic[1]; *out = q->irr;  return 1;
    case PIC1_DATA: q = &p->pic[1]; *out = q->imr;  return 1;
    default:        return 0;
    }
}

static void pic_line_set(pic8259 *q, unsigned line, int level)
{
    const uint8_t bit = (uint8_t)(1u << line);
    if (level) {
        q->lines |= bit;
        q->irr |= bit;
    } else {
        q->lines &= (uint8_t)~bit;
        q->irr &= (uint8_t)~bit;
    }
}

/* The master's ICW3 is a bitmap. Use its lowest set bit as the slave
 * input and fall back to IRQ2 when the bitmap is zero. */
static unsigned pic_cascade_line(const pic8259 *master)
{
    if (!master->icw3) return 2;
    for (unsigned bit = 0; bit < 8; bit++)
        if (master->icw3 & (1u << bit)) return bit;
    return 2;
}

void pic_raise(pic_pair *p, unsigned irq, int level)
{
    if (irq >= 16) return;
    pic_line_set(&p->pic[irq / 8], irq % 8, level);
    pic_update_outputs(p);
}

static void pic_accept(pic8259 *q, unsigned line)
{
    const uint8_t bit = (uint8_t)(1u << line);
    q->irr &= (uint8_t)~bit;
    if (!q->auto_eoi) q->isr |= bit;
}

int pic_acknowledge(pic_pair *p)
{
    pic8259 *master = &p->pic[0], *slave = &p->pic[1];
    const unsigned cascade = pic_cascade_line(master);
    const unsigned master_requests = pic_requests(master);
    for (unsigned line = 0; line < 8; line++) {
        if (!(master_requests & (1u << line))) continue;
        pic_accept(master, line);
        if (line == cascade && !master->single) {
            const unsigned slave_requests = pic_requests(slave);
            for (unsigned child = 0; child < 8; child++) {
                if (!(slave_requests & (1u << child))) continue;
                pic_accept(slave, child);
                if (pic_requests(slave)) master->irr |= (uint8_t)(1u << cascade);
                pic_update_outputs(p);
                return slave->vector_base | child;
            }
            pic_update_outputs(p);
            return slave->vector_base | 7;
        }
        pic_update_outputs(p);
        return master->vector_base | line;
    }
    return -1;
}

int pic_pending(const pic_pair *p)
{
    return p->pic[0].out;
}
