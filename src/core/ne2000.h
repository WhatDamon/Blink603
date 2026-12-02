/* NE2000-compatible DP8390 Ethernet controller. The PCI function exposes
 * a 32-byte I/O window and signals BeBox interrupt line 18. */
#ifndef BEBOS_CORE_NE2000_H
#define BEBOS_CORE_NE2000_H

#include <stddef.h>
#include <stdint.h>

#define NE2000_IO_BASE   0x00e0u
#define NE2000_IO_SIZE   0x0020u
#define NE2000_MEM_SIZE  0x8000u
#define NE2000_IRQ_LINE  18u
#define NE2000_PCI_VENDOR 0x10ecu
#define NE2000_PCI_DEVICE 0x8029u
#define NE2000_PCI_DEVNUM 0x78u

typedef struct {
    int      present;

    uint8_t  cr;
    uint8_t  pstart;
    uint8_t  pstop;       /* Exclusive end of the receive ring. */
    uint8_t  tsr;
    uint8_t  tpsr;
    uint16_t tbcr;        /* Transmit length in bytes. */
    uint8_t  isr;         /* Write one to clear. */
    uint16_t rsar;        /* Remote DMA address. */
    uint16_t rbcr;        /* Remote DMA bytes remaining. */
    uint8_t  rcr;
    uint8_t  tcr;
    uint8_t  dcr;
    uint8_t  imr;

    uint8_t  par[6];
    uint8_t  curr;        /* Current receive page. */
    uint8_t  mar[8];

    uint8_t  rsr;         /* Receive status, page 0 offset 0x0c. */

    uint8_t  mem[NE2000_MEM_SIZE];

    uint64_t tx_bytes;
    uint64_t rx_bytes;

    /* Receive-ring boundary, paired with CURR. */
    uint8_t  bnry;

    uint8_t  tx_frame[1600];
    uint16_t tx_len;
    int      tx_ready;

    int      rx_have;
} ne2000_dev;

void ne2000_reset(ne2000_dev *n);

static inline int ne2000_claims(uint16_t port)
{
    return port >= NE2000_IO_BASE && port < NE2000_IO_BASE + NE2000_IO_SIZE;
}

/* Port accesses return 1 when claimed. */
int ne2000_io_read(ne2000_dev *n, uint16_t port, uint8_t *out);
int ne2000_io_write(ne2000_dev *n, uint16_t port, uint8_t val);

int ne2000_irq_pending(const ne2000_dev *n);

/* The host backend exchanges Ethernet II frames without a preamble. */

/* Consume a pending transmit frame. Return the bytes copied, or 0 when
 * the arguments are invalid or no frame is pending. */
int ne2000_take_tx(ne2000_dev *n, void *buf, size_t len);

/* Inject a receive frame without its FCS. Return 0 on success or -1 if
 * the frame is too large or the ring has no space. */
int ne2000_push_rx(ne2000_dev *n, const void *buf, size_t len);

#endif /* BEBOS_CORE_NE2000_H */
