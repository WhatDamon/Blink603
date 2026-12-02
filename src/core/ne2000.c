#include <string.h>

#include "core/ne2000.h"

#define CR_STP   0x01u   /* Stop */
#define CR_STA   0x02u   /* Start */
#define CR_TXP   0x04u   /* Transmit Packet */
#define CR_RD2   0x20u

#define ISR_PRX  0x01u   /* Packet Received */
#define ISR_PTX  0x02u   /* Packet Transmitted */
#define ISR_OVW  0x10u   /* Overwrite Warning */
#define ISR_RDC  0x40u   /* Remote DMA Complete */
#define ISR_RST  0x80u   /* Reset status */

/* Default MAC for the emulated adapter. */
static const uint8_t k_mac[6] = { 0x00, 0xe0, 0x4c, 0x42, 0x65, 0x00 };

static void ne_reset_port(ne2000_dev *n)
{
    n->cr = 0x21;
    n->isr = ISR_RST;
    n->imr = n->dcr = n->rcr = n->tcr = 0;
    n->tx_ready = n->rx_have = 0;
    n->tx_len = 0;
    memset(n->mem, 0, sizeof n->mem);
    for (unsigned i = 0; i < sizeof k_mac; ++i)
        n->mem[2 * i] = n->mem[2 * i + 1] = k_mac[i];
    memset(n->mem + 12, 0x57, 4);
}

void ne2000_reset(ne2000_dev *n)
{
    if (!n) return;
    memset(n, 0, sizeof *n);

    n->pstart = 0x46;
    n->pstop  = 0x80;

    memcpy(n->par, k_mac, 6);

    /* The original fills each multicast filter byte with 0x57. */
    memset(n->mar, 0x57, 8);

    ne_reset_port(n);
    n->present = 1;
}

static int ne_page(const ne2000_dev *n)
{
    return (n->cr >> 6) & 3;
}

/* Advance remote DMA, wrapping at the receive-ring boundary. */
static void ne_advance(ne2000_dev *n)
{
    ++n->rsar;
    if (n->pstart < n->pstop && n->rsar == (unsigned)n->pstop * 256)
        n->rsar = (uint16_t)((unsigned)n->pstart * 256);
    if (n->rbcr > 0) {
        n->rbcr--;
        if (n->rbcr == 0) n->isr |= ISR_RDC;
    }
}

/* Capture TBCR bytes from the TPSR page for the host backend. */
static void ne_capture_tx(ne2000_dev *n)
{
    if (n->tbcr == 0 || n->tbcr > sizeof n->tx_frame) {
        n->tx_len   = 0;
        n->tx_ready = 0;
        return;
    }

    size_t off = (size_t)n->tpsr * 256u;
    if (off + n->tbcr > sizeof n->mem) {
        n->tx_len   = 0;
        n->tx_ready = 0;
        return;
    }

    memcpy(n->tx_frame, n->mem + off, n->tbcr);
    n->tx_len   = n->tbcr;
    n->tx_ready = 1;
}

int ne2000_take_tx(ne2000_dev *n, void *buf, size_t len)
{
    if (!n || !buf || !n->tx_ready || n->tx_len == 0) return 0;

    size_t cnt = n->tx_len < len ? n->tx_len : len;
    memcpy(buf, n->tx_frame, cnt);

    n->tx_ready = 0;
    n->tx_len   = 0;
    return (int)cnt;
}

static int ne_accept_destination(const ne2000_dev *n, const uint8_t dest[6])
{
    if (n->rcr & 0x10) return 1;
    static const uint8_t broadcast[6] = {255, 255, 255, 255, 255, 255};
    if (memcmp(dest, broadcast, sizeof broadcast) == 0) return (n->rcr & 4) != 0;
    if (!(dest[0] & 1)) return memcmp(dest, n->par, sizeof n->par) == 0;
    if (!(n->rcr & 8)) return 0;
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < 6; ++i) {
        unsigned byte = dest[i];
        for (unsigned bit = 0; bit < 8; ++bit, byte >>= 1) {
            const unsigned carry = ((crc >> 31) ^ byte) & 1;
            crc <<= 1;
            if (carry) crc ^= 0x04c11db7u;
        }
    }
    return (n->mar[crc >> 29] & (1u << ((crc >> 26) & 7))) != 0;
}

int ne2000_push_rx(ne2000_dev *n, const void *buf, size_t len)
{
    if (!n || !buf || !len || len > sizeof n->mem - 4 || !(n->cr & CR_STA) ||
        (n->rcr & 0x20) || n->pstart >= n->pstop || n->pstop > sizeof n->mem / 256u ||
        n->curr < n->pstart || n->curr >= n->pstop || n->bnry < n->pstart || n->bnry >= n->pstop)
        return -1;
    uint8_t dest[6] = {0};
    memcpy(dest, buf, len < sizeof dest ? len : sizeof dest);
    if (!ne_accept_destination(n, dest)) return -1;

    const size_t wire_len = len < 60 ? 60 : len;
    const unsigned pages = (unsigned)((wire_len + 4 + 255) / 256);
    const unsigned ring_pages = n->pstop - n->pstart;
    const unsigned available = (n->bnry + ring_pages - n->curr - 1) % ring_pages;
    if (pages > available) {
        n->isr |= ISR_OVW;
        return -1;
    }
    const size_t ring_start = (size_t)n->pstart * 256;
    const size_t ring_end = (size_t)n->pstop * 256;
    size_t cursor = (size_t)n->curr * 256;
    n->curr = (uint8_t)(n->pstart + (n->curr - n->pstart + pages) % ring_pages);
    n->rsr = 1 | ((dest[0] & 1) << 5);
    const unsigned length = (unsigned)wire_len + 4;
    n->mem[cursor++] = n->rsr;
    n->mem[cursor++] = n->curr;
    n->mem[cursor++] = (uint8_t)length;
    n->mem[cursor++] = (uint8_t)(length >> 8);
    const uint8_t *frame = buf;
    for (size_t i = 0; i < wire_len; ++i) {
        if (cursor == ring_end) cursor = ring_start;
        n->mem[cursor++] = i < len ? frame[i] : 0;
    }
    n->isr   |= ISR_PRX;
    n->rx_bytes += len;
    n->rx_have  = 1;

    return 0;
}

int ne2000_io_read(ne2000_dev *n, uint16_t port, uint8_t *out)
{
    if (!n || !out || !n->present) return 0;
    const unsigned off = port & 0x1fu;
    if (off >= 0x18u) {
        ne_reset_port(n);
        *out = 0;
        return 1;
    }

    /* The data port is available on every register page. */
    if (off == 0x10u) {
        if (n->rbcr == 0) { *out = 0xff; return 1; }
        *out = (n->rsar < sizeof n->mem) ? n->mem[n->rsar] : 0xff;
        ne_advance(n);
        return 1;
    }

    if (off == 0x00u) { *out = n->cr; return 1; }

    const int page = ne_page(n);

    if (page == 0) {
        switch (off) {
        case 0x03: *out = n->bnry;   return 1;
        case 0x04: *out = n->tsr;    return 1;
        case 0x07: *out = n->isr;    return 1;
        case 0x08: *out = (uint8_t)(n->rsar & 0xff);        return 1;
        case 0x09: *out = (uint8_t)((n->rsar >> 8) & 0xff); return 1;
        case 0x0a: *out = 0x50;     return 1;
        case 0x0b: *out = 0x43;     return 1;
        case 0x0c: *out = n->rsr;   return 1;
        }
    } else if (page == 1) {
        if (off >= 0x01u && off <= 0x06u) { *out = n->par[off - 1]; return 1; }
        switch (off) {
        case 0x07: *out = n->curr;   return 1;
        default:
            if (off >= 0x08u && off <= 0x0fu) { *out = n->mar[off - 8]; return 1; }
        }
    } else if (page == 2) {
        switch (off) {
        case 0x01: *out = n->pstart; return 1;
        case 0x02: *out = n->pstop;  return 1;
        case 0x04: *out = n->tpsr;   return 1;
        case 0x0c: *out = n->rcr | 0xc0u; return 1;
        case 0x0d: *out = n->tcr | 0xe0u; return 1;
        case 0x0e: *out = n->dcr | 0x80u; return 1;
        case 0x0f: *out = n->imr | 0x80u; return 1;
        }
    }

    /* Reserved registers are claimed and read as zero. */
    *out = 0;
    return 1;
}

int ne2000_io_write(ne2000_dev *n, uint16_t port, uint8_t val)
{
    if (!n || !n->present) return 0;
    const unsigned off = port & 0x1fu;
    if (off > 0x10u) return 1;

    if (off == 0x10u) {
        if (n->rbcr) {
            if (n->rsar >= 0x4000 && n->rsar < sizeof n->mem) n->mem[n->rsar] = val;
            ne_advance(n);
        }
        return 1;
    }

    if (off == 0x00u) {
        unsigned running = n->cr & CR_STA;
        if (val & CR_STP) { running = 0; n->isr |= ISR_RST; }
        else if (val & CR_STA) { running = CR_STA; n->isr &= (uint8_t)~ISR_RST; }
        n->cr = (uint8_t)((running ? CR_STA : CR_STP) | (n->cr & CR_TXP) | (val & 0xf8));
        if (val & CR_TXP) n->cr |= CR_TXP;
        if ((val & 0x38) && !(val & CR_RD2) && !n->rbcr) n->isr |= ISR_RDC;
        if ((val & 0x38) == CR_RD2) n->rbcr = 0;
        if ((val & CR_TXP) && running) {
            n->isr |= ISR_PTX;
            n->tsr = 1;
            n->cr &= (uint8_t)~CR_TXP;
            ne_capture_tx(n);
            if (n->tx_ready) n->tx_bytes++;
        }
        return 1;
    }

    const int page = ne_page(n);

    if (page == 0) {
        switch (off) {
        case 0x01: n->pstart = val; return 1;
        case 0x02: n->pstop  = val; return 1;
        case 0x03: n->bnry   = val; return 1;
        case 0x04: n->tpsr   = val; return 1;
        case 0x05: n->tbcr = (uint16_t)((n->tbcr & 0xff00) | val);        return 1;
        case 0x06: n->tbcr = (uint16_t)((n->tbcr & 0x00ff) | (val << 8)); return 1;
        case 0x07: n->isr &= (uint8_t)~(val & 0x7f); return 1;
        case 0x08: n->rsar = (uint16_t)((n->rsar & 0xff00) | val);        return 1;
        case 0x09: n->rsar = (uint16_t)((n->rsar & 0x00ff) | (val << 8)); return 1;
        case 0x0a: n->rbcr = (uint16_t)((n->rbcr & 0xff00) | val);        return 1;
        case 0x0b: n->rbcr = (uint16_t)((n->rbcr & 0x00ff) | (val << 8)); return 1;
        case 0x0c: n->rcr = val & 0x3fu; return 1;
        case 0x0d: n->tcr = val & 0x1fu; return 1;
        case 0x0e: n->dcr = val & 0x7fu; return 1;
        case 0x0f: n->imr = val & 0x7fu; return 1;
        }
    } else if (page == 1) {
        if (off >= 0x01u && off <= 0x06u) { n->par[off - 1] = val; return 1; }
        switch (off) {
        case 0x07: n->curr = val; return 1;
        default:
            if (off >= 0x08u && off <= 0x0fu) { n->mar[off - 8] = val; return 1; }
        }
    } else if (page == 2) {
        switch (off) {
        case 0x01: n->pstart = val; return 1;
        case 0x02: n->pstop = val; return 1;
        case 0x04: n->tpsr = val; return 1;
        }
    }

    return 1;
}

int ne2000_irq_pending(const ne2000_dev *n)
{
    if (!n || !n->present) return 0;
    return (n->imr & n->isr & 0x7fu) != 0;
}
