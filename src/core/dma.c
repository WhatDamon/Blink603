/* 8237 register and transfer model. Memory accesses go through bus callbacks. */

#include "core/dma.h"

#include <string.h>

static const uint8_t page_ports[] = {0x87, 0x83, 0x81, 0x82, 0x8f, 0x8b, 0x89, 0x8a};

void dma_reset(dma_dev *d)
{
    for (int i = 0; i < DMA_CHANNELS; i++) {
        d->addr[i]  = 0;
        d->count[i] = 0;
        d->base_addr[i] = d->base_count[i] = 0;
        d->page[i]  = 0;
        d->mode[i]  = 0;
        d->transfer_size[i] = i >= 4;
    }
    memset(d->high_page, 0, sizeof d->high_page);
    /* Reset masks every channel. */
    d->mask     = 0x0f;
    d->status   = 0;
    d->command  = 0;
    d->request  = 0;
    d->flipflop = 0;
}

int dma_claims(uint16_t port)
{
    return port <= 0x0f || (port >= 0x80 && port <= 0x8f) ||
           (port >= 0xc0 && port <= 0xdf) || (port >= 0x480 && port <= 0x48f) ||
           port == 0x40b || port == 0x4d6;
}

int dma_channel_unmasked(const dma_dev *d, unsigned ch)
{
    if (ch >= DMA_CHANNELS) return 0;
    return !(d->command & 4) && ((d->mask >> (ch & 3)) & 1u) == 0;
}

uint32_t dma_channel_phys(const dma_dev *d, unsigned ch)
{
    if (!d || ch >= DMA_CHANNELS) return 0;
    /* BeBox leaves bit 7 of the high page out of the DMA address. */
    const uint32_t high = (uint32_t)(d->high_page[page_ports[ch] & 0x0f] & 0x7f) << 24;
    if (d->transfer_size[ch] == 1)
        return high | ((uint32_t)(d->page[ch] & 0xfe) << 16) | ((uint32_t)d->addr[ch] << 1);
    return high | ((uint32_t)d->page[ch] << 16) | d->addr[ch];
}

static int dma_advance(dma_dev *d, unsigned ch)
{
    const unsigned step = d->transfer_size[ch] == 3 ? 2 : 1;
    d->addr[ch] += (d->mode[ch] & 0x20) ? -(int)step : (int)step;
    if (d->count[ch] >= step) {
        d->count[ch] -= step;
        return 0;
    }
    d->status |= (uint8_t)(1u << (ch & 3));
    if (d->mode[ch] & 0x10) {
        d->addr[ch] = d->base_addr[ch];
        d->count[ch] = d->base_count[ch];
    } else {
        d->count[ch] = 0xffffu;
        d->mask |= (uint8_t)(1u << (ch & 3));
    }
    return 1;
}

int dma_channel_read_byte(dma_dev *d, unsigned ch,
                          dma_bus_read_fn rd, void *user, uint8_t *out)
{
    if (!d || ch >= DMA_CHANNELS || !rd || !out) return -1;
    if (!dma_channel_unmasked(d, ch)) return -1;

    uint8_t v = 0;
    if (rd(user, dma_channel_phys(d, ch), &v) != 0) return -1;

    *out = v;
    dma_advance(d, ch);
    return 0;
}

unsigned dma_channel_read_transfer(dma_dev *d, unsigned ch, dma_bus_read_fn rd,
                                   void *user, uint8_t out[2])
{
    if (!d || ch >= DMA_CHANNELS || !rd || !out || !dma_channel_unmasked(d, ch))
        return 0;
    const uint32_t phys = dma_channel_phys(d, ch);
    const unsigned bytes = d->transfer_size[ch] ? 2 : 1;
    uint8_t data[2];
    for (unsigned i = 0; i < bytes; i++)
        if (rd(user, phys + i, &data[i]) != 0) return 0;
    memcpy(out, data, bytes);
    dma_advance(d, ch);
    return bytes;
}

unsigned dma_channel_write_fill(dma_dev *d, unsigned ch, dma_bus_write_fn wr,
                                void *user, uint8_t byte)
{
    if (!d || ch >= DMA_CHANNELS || !wr || !dma_channel_unmasked(d, ch)) return 0;
    const uint32_t phys = dma_channel_phys(d, ch);
    const unsigned bytes = d->transfer_size[ch] ? 2 : 1;
    for (unsigned i = 0; i < bytes; i++)
        if (wr(user, phys + i, byte) != 0) return 0;
    dma_advance(d, ch);
    return bytes;
}

size_t dma_channel_transfer_bytes(dma_dev *d, unsigned ch, dma_bus_read_fn rd,
                                  dma_bus_write_fn wr, void *user, uint8_t *buf,
                                  size_t len, int *terminal)
{
    if (!terminal) return 0;
    *terminal = 0;
    if (!d || !buf || !dma_channel_unmasked(d, ch) || d->transfer_size[ch] != 0)
        return 0;

    const unsigned type = (d->mode[ch] >> 2) & 3;
    const unsigned service = d->mode[ch] >> 6;
    if (service == 3 || (type != 1 && type != 2) ||
        (type == 1 && (!wr || rd)) || (type == 2 && (!rd || wr)))
        return 0;

    size_t moved = 0;
    while (moved < len) {
        const uint32_t phys = dma_channel_phys(d, ch);
        const int rc = rd ? rd(user, phys, &buf[moved]) : wr(user, phys, buf[moved]);
        if (rc != 0) break;
        ++moved;
        if (dma_advance(d, ch)) {
            *terminal = 1;
            break;
        }
    }
    return moved;
}

int dma_io_write(dma_dev *d, uint16_t port, uint8_t val)
{
    const unsigned base = port >= 0xc0 && port < 0xe0 ? 4 : 0;
    const unsigned off = base ? (port - 0xc0u) >> 1 : port;

    switch (off) {
    case 0x00: case 0x02: case 0x04: case 0x06: {
        unsigned ch = base + off / 2u;
        if (ch < DMA_CHANNELS) {
            if (!d->flipflop)
                d->addr[ch] = (uint16_t)((d->base_addr[ch] & 0xff00u) | val);
            else
                d->addr[ch] = (uint16_t)((d->base_addr[ch] & 0x00ffu) | ((uint16_t)val << 8));
            d->base_addr[ch] = d->addr[ch];
            d->flipflop ^= 1;
        }
        break;
    }
    case 0x01: case 0x03: case 0x05: case 0x07: {
        unsigned ch = base + off / 2u;
        if (ch < DMA_CHANNELS) {
            if (!d->flipflop)
                d->count[ch] = (uint16_t)((d->base_count[ch] & 0xff00u) | val);
            else
                d->count[ch] = (uint16_t)((d->base_count[ch] & 0x00ffu) | ((uint16_t)val << 8));
            d->base_count[ch] = d->count[ch];
            d->flipflop ^= 1;
        }
        break;
    }
    case 0x08:
        d->command = val;
        break;
    case 0x09:
        d->request = val;
        break;
    case 0x0a: {
        /* Each controller's mask uses local channel numbers 0-3. */
        unsigned ch = (val & 0x03u);
        if (ch < DMA_CHANNELS) {
            if (val & 0x04u)
                d->mask |= (uint8_t)(1u << ch);
            else
                d->mask &= (uint8_t)~(1u << ch);
        }
        break;
    }
    case 0x0b: {
        unsigned ch = base + (val & 0x03u);
        if (ch < DMA_CHANNELS) d->mode[ch] = val;
        break;
    }
    case 0x0c:
        d->flipflop = 0;
        break;
    case 0x0d:
        d->flipflop = d->status = d->request = 0;
        d->mask = 0x0f;
        break;
    case 0x0e:
        d->mask = 0;
        break;
    case 0x0f:
        d->mask = val & 0x0f;
        break;
    default:
        for (unsigned ch = 0; ch < DMA_CHANNELS; ch++)
            if (port == page_ports[ch]) d->page[ch] = val;
        break;
    }
    return 1;
}

int dma_io_read(dma_dev *d, uint16_t port, uint8_t *out)
{
    const unsigned base = port >= 0xc0 && port < 0xe0 ? 4 : 0;
    const unsigned off = base ? (port - 0xc0u) >> 1 : port;

    switch (off) {
    case 0x00: case 0x02: case 0x04: case 0x06: {
        unsigned ch = base + off / 2u;
        if (ch < DMA_CHANNELS) {
            /* Reads share the write flip-flop and return the low byte first. */
            if (!d->flipflop)
                *out = (uint8_t)(d->addr[ch] & 0xffu);
            else
                *out = (uint8_t)(d->addr[ch] >> 8);
            d->flipflop ^= 1;
        } else {
            *out = 0xff;
        }
        break;
    }
    case 0x01: case 0x03: case 0x05: case 0x07: {
        unsigned ch = base + off / 2u;
        if (ch < DMA_CHANNELS) {
            if (!d->flipflop)
                *out = (uint8_t)(d->count[ch] & 0xffu);
            else
                *out = (uint8_t)(d->count[ch] >> 8);
            d->flipflop ^= 1;
        } else {
            *out = 0xff;
        }
        break;
    }
    case 0x08:
        *out = d->status;
        d->status &= 0xf0;
        break;
    case 0x0f:
        *out = d->mask;
        break;
    default:
        *out = 0xff;
        for (unsigned ch = 0; ch < DMA_CHANNELS; ch++)
            if (port == page_ports[ch]) *out = d->page[ch];
        break;
    }
    return 1;
}

void dma_pair_reset(dma_pair *p)
{
    dma_reset(&p->master);
    dma_reset(&p->slave);
}

int dma_pair_write(dma_pair *p, uint16_t port, uint8_t val)
{
    if (port >= 0x480 && port <= 0x48f) {
        p->master.high_page[port & 0x0f] = val;
        p->slave.high_page[port & 0x0f] = val;
        return 1;
    }
    if (port == 0x40b || port == 0x4d6) {
        const unsigned base = port == 0x4d6 ? 4 : 0;
        dma_dev *d = base ? &p->slave : &p->master;
        d->transfer_size[base + (val & 3)] = (val >> 2) & 3;
        return 1;
    }
    if (port <= 0x0f || (port >= 0x80 && port <= 0x8f)) {
        dma_io_write(&p->master, port, val);
        /* Mirror page writes to both controllers. The port selects the
         * controller on readback. */
        if (port >= 0x88 && port <= 0x8f)
            dma_io_write(&p->slave, port, val);
        return 1;
    }
    if (port >= 0xc0 && port <= 0xdf) {
        dma_io_write(&p->slave, port, val);
        return 1;
    }
    return 0;
}

int dma_pair_read(dma_pair *p, uint16_t port, uint8_t *out)
{
    if (port >= 0x480 && port <= 0x48f) {
        *out = p->master.high_page[port & 0x0f];
        return 1;
    }
    if (port == 0x40b || port == 0x4d6) {
        *out = 0xff;
        return 1;
    }
    if (port <= 0x0f || (port >= 0x80 && port <= 0x8f)) {
        if (port >= 0x88 && port <= 0x8f && (p->slave.mask || p->slave.command))
            dma_io_read(&p->slave, port, out);
        else
            dma_io_read(&p->master, port, out);
        return 1;
    }
    if (port >= 0xc0 && port <= 0xdf) {
        dma_io_read(&p->slave, port, out);
        return 1;
    }
    return 0;
}
