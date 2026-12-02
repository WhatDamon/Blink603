#include "core/uart.h"

#include <stdio.h>
#include <string.h>

static void refresh_lsr(uart_dev *u);

/* Prime RBR when installing scripted input and refill it after each read.
 * A guest polling LSR needs DR set before it attempts the first read. */
static void rx_advance(uart_dev *u)
{
    u->rx_saved_latched = 0;
    if (u->rx_saved_pos < u->rx_saved_count) {
        u->rbr = u->rx_saved[u->rx_saved_pos++];
        u->rx_saved_latched = 1;
        u->rx_ready = 1;
    } else if (u->rx_inject && u->rx_inject_pos < u->rx_inject_len) {
        u->rbr = u->rx_inject[u->rx_inject_pos++];
        u->rx_ready = 1;
    } else {
        u->rx_ready = 0;
    }
    refresh_lsr(u);
}

void uart_set_rx_script(uart_dev *u, const uint8_t *data, int len)
{
    if (!u) return;
    u->rx_inject     = data;
    u->rx_inject_len = (data && len > 0) ? len : 0;
    u->rx_inject_pos = 0;
    u->rx_bytes      = 0;
    if (!u->rx_saved_latched) rx_advance(u);
}

static void refresh_lsr(uart_dev *u)
{
    uint8_t lsr = UART_LSR_THRE | UART_LSR_TEMT | (u->lsr & 0x1e);
    if (u->rx_ready)          lsr |= UART_LSR_DR;
    u->lsr = lsr;
}

void uart_poll_host(uart_dev *u)
{
    if (u->rx_ready || (u->mcr & 0x10) || !u->host_rx) return;
    uint8_t byte;
    if (u->host_rx(u->host_user, &byte) == 1) {
        u->rbr = byte;
        u->rx_ready = 1;
        refresh_lsr(u);
    }
}

static void loopback_receive(uart_dev *u, uint8_t byte)
{
    if (!u->rx_ready) {
        u->rbr = byte;
        u->rx_ready = 1;
        u->rx_saved_latched = 1;
        return;
    }
    const unsigned queued = u->rx_saved_count - u->rx_saved_pos;
    if (!(u->fcr & 1) || queued >= sizeof u->rx_saved - 1) {
        u->lsr |= UART_LSR_OE;
        return;
    }
    if (u->rx_saved_count == sizeof u->rx_saved) {
        memmove(u->rx_saved, u->rx_saved + u->rx_saved_pos, queued);
        u->rx_saved_count = queued;
        u->rx_saved_pos = 0;
    }
    u->rx_saved[u->rx_saved_count++] = byte;
}

void uart_reset(uart_dev *u)
{
    if (!u) return;
    u->rbr = u->thr = 0;
    u->ier = u->iir = u->fcr = u->lcr = 0;
    u->mcr = 0;
    u->msr = 0xb0;
    u->scr = 0;
    u->dll = u->dlm = 0;
    u->rx_ready = 0;
    u->lsr = 0;
    u->tx_irq_pending = 0;
    u->tx_bytes = 0;
    u->rx_bytes = 0;
    u->out_head = 0;
    /* The caller reapplies host logging settings after reset. */
    u->log_tx = 0;
    u->log_fp = NULL;
    u->tx_observer = NULL;
    u->tx_user = NULL;
    u->host_tx = NULL;
    u->host_rx = NULL;
    u->host_user = NULL;
    u->rx_saved_count = u->rx_saved_pos = 0;
    u->rx_saved_latched = 0;
    u->rx_inject = NULL;
    u->rx_inject_len = 0;
    u->rx_inject_pos = 0;
    refresh_lsr(u);
}

void uart_attach(uart_dev *u, int present)
{
    if (!u) return;
    u->present = present;
    uart_reset(u);
}

int uart_write(uart_dev *u, unsigned offset, uint8_t val)
{
    if (!u || offset > 7) return 0;

    /* DLAB redirects offsets 0 and 1 to the baud divisor. */
    const int dlab = (u->lcr & 0x80u) != 0;

    switch (offset) {
    case 0:
        if (dlab) { u->dll = val; break; }
        u->thr = val;
        u->out_head = val;
        u->tx_bytes++;
        u->tx_irq_pending = 1;
        if (u->mcr & 0x10) {
            loopback_receive(u, val);
            break;
        }
        if (u->log_fp) {
            fputc(val, u->log_fp);
            fflush(u->log_fp);
        }
        if (u->log_tx) {
            /* Flush diagnostic bytes so they survive a crash. */
            fputc(val, stdout);
            fflush(stdout);
        }
        if (u->tx_observer) u->tx_observer(u->tx_user, val);
        if (u->host_tx) u->host_tx(u->host_user, val);
        break;
    case 1:
        if (dlab) {
            u->dlm = val;
        } else {
            if ((val & UART_IER_THRI) && !(u->ier & UART_IER_THRI))
                u->tx_irq_pending = 1;
            u->ier = val & 0x0f;
        }
        break;
    case 2:
        u->fcr = val;
        if (val & 2) {
            u->rx_saved_count = u->rx_saved_pos = 0;
            u->rx_saved_latched = u->rx_ready = 0;
        }
        break;
    case 3:
        u->lcr = val;
        break;
    case 4:
        u->mcr = val & 0x1f;
        break;
    case 5:
        /* Ignore writes to the read-only LSR. */
        break;
    case 6:
        /* Read-only modem status. */
        break;
    case 7:
        u->scr = val;
        break;
    default:
        return 0;
    }

    refresh_lsr(u);
    return 1;
}

static uint8_t uart_interrupt_id(const uart_dev *u)
{
    const uint8_t fifo = (u->fcr & 1) ? 0xc0 : 0;
    if ((u->ier & 4) && (u->lsr & UART_LSR_OE)) return fifo | 6;
    if ((u->ier & UART_IER_RDI) && u->rx_ready) return fifo | 4;
    if ((u->ier & UART_IER_THRI) && u->tx_irq_pending) return fifo | 2;
    if ((u->ier & 8) && (u->msr & 15)) return fifo;
    return fifo | 1;
}

int uart_irq_pending(const uart_dev *u)
{
    return (u->mcr & 8) && !(uart_interrupt_id(u) & 1);
}

int uart_read(uart_dev *u, unsigned offset, uint8_t *out)
{
    if (!u || !out || offset > 7) return 0;
    if (offset == 0 || offset == 2 || offset == 5) uart_poll_host(u);

    const int dlab = (u->lcr & 0x80u) != 0;

    switch (offset) {
    case 0:
        if (dlab) { *out = u->dll; break; }
        *out = u->rx_ready ? u->rbr : 0;
        /* Refill from the script or clear DR when the last byte is consumed. */
        u->rx_bytes += u->rx_ready ? 1u : 0u;
        rx_advance(u);
        break;
    case 1:
        *out = dlab ? u->dlm : u->ier;
        break;
    case 2:
        *out = uart_interrupt_id(u);
        if ((*out & 15) == 2) u->tx_irq_pending = 0;
        break;
    case 3:
        *out = u->lcr;
        break;
    case 4:
        *out = u->mcr;
        break;
    case 5:
        refresh_lsr(u);
        *out = u->lsr;
        u->lsr &= 0xe1;
        break;
    case 6:
        if (u->mcr & 0x10) {
            /* Local loopback presents RTS, DTR, OUT1 and OUT2 on the modem inputs. */
            *out = (uint8_t)(((u->mcr & 2) << 3) | ((u->mcr & 1) << 5) |
                             ((u->mcr & 12) << 4));
        } else {
            *out = u->msr;
            u->msr &= 0xf0;
        }
        break;
    case 7:
        *out = u->scr;
        break;
    default:
        return 0;
    }

    refresh_lsr(u);
    return 1;
}
