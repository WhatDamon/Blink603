/* 16550-compatible serial ports. Each port has eight registers. DLAB
 * selects the baud divisor at offsets 0 and 1. The guest polls THRE before
 * writing and DR before reading. */
#ifndef BEBUS_UART_H
#define BEBUS_UART_H

#include <stdint.h>
#include <stdio.h>

#define UART_LSR_DR   0x01u /* Receive data ready. */
#define UART_LSR_OE   0x02u /* Overrun error. */
#define UART_LSR_THRE 0x20u /* Transmit holding register empty. */
#define UART_LSR_TEMT 0x40u /* Transmitter empty. */

#define UART_IER_RDI  0x01u /* Receive data interrupt enable. */
#define UART_IER_THRI 0x02u /* Transmit holding register empty interrupt enable. */

typedef struct {
    uint8_t rbr;
    uint8_t thr;
    uint8_t ier;
    uint8_t iir;      /* Synthesized on read. */
    uint8_t fcr;
    uint8_t lcr;
    uint8_t mcr;
    uint8_t lsr;
    uint8_t msr;
    uint8_t scr;
    uint8_t dll;
    uint8_t dlm;

    int     rx_ready;   /* RBR contains a byte. */
    int     tx_irq_pending; /* THR completion latched until an IIR read. */
    int     present;

    uint64_t tx_bytes;
    uint64_t rx_bytes;
    int      log_tx;
    void    (*tx_observer)(void *user, uint8_t byte);
    void    *tx_user;
    FILE    *log_fp;    /* Optional host output file. */
    void    (*host_tx)(void *, uint8_t);
    int     (*host_rx)(void *, uint8_t *);
    void    *host_user;
    uint8_t  out_head;

    uint8_t  rx_saved[64];  /* Pending receive FIFO bytes. */
    unsigned rx_saved_count, rx_saved_pos;
    int rx_saved_latched;
    const uint8_t *rx_inject;
    int      rx_inject_len;
    int      rx_inject_pos;
} uart_dev;

/* Reset LSR to THRE | TEMT (0x60). DR stays clear until data arrives. */
void uart_reset(uart_dev *u);

void uart_attach(uart_dev *u, int present);

/* Register accesses return 1 when the port is claimed. */
int  uart_write(uart_dev *u, unsigned offset, uint8_t val);

int  uart_read(uart_dev *u, unsigned offset, uint8_t *out);

/* The OUT2 bit gates the interrupt output. */
int uart_irq_pending(const uart_dev *u);
void uart_poll_host(uart_dev *u);

/* Borrow the caller's input buffer and immediately prime RBR. Pass NULL
 * or a nonpositive length to clear the script. */
void uart_set_rx_script(uart_dev *u, const uint8_t *data, int len);

#endif /* BEBUS_UART_H */
