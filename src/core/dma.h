/* Dual 8237 DMA controllers. The primary window is 0x00-0x0f and the
 * secondary window is 0xc0-0xdf. Page registers are at 0x80-0x8f,
 * high-page bytes at 0x480-0x48f, and extended modes at 0x40b/0x4d6. */

#ifndef BEBOX_DMA_H
#define BEBOX_DMA_H

#include <stddef.h>
#include <stdint.h>

#define DMA_CHANNELS 8

typedef struct {
    /* Address/count accesses alternate low and high bytes. */
    uint16_t addr[DMA_CHANNELS];
    uint16_t count[DMA_CHANNELS];
    uint16_t base_addr[DMA_CHANNELS], base_count[DMA_CHANNELS];
    uint8_t  page[DMA_CHANNELS];   /* Address bits 16-23. */
    uint8_t  high_page[16];        /* Raw bytes for 0x480-0x48f readback. */
    uint8_t  transfer_size[DMA_CHANNELS]; /* Size field from the extended mode register. */

    uint8_t  mode[DMA_CHANNELS];
    uint8_t  mask;                 /* Set bits mask the corresponding channels. */
    uint8_t  status;               /* Terminal count and request bits read at 0x08. */
    uint8_t  command;
    uint8_t  request;

    int      flipflop;             /* Zero selects the low byte. */
} dma_dev;

void dma_reset(dma_dev *d);

/* Port accesses return 1 when claimed. */
int  dma_io_write(dma_dev *d, uint16_t port, uint8_t val);
int  dma_io_read(dma_dev *d, uint16_t port, uint8_t *out);

int  dma_claims(uint16_t port);

typedef struct {
    dma_dev master;
    dma_dev slave;
} dma_pair;

void dma_pair_reset(dma_pair *p);
int  dma_pair_write(dma_pair *p, uint16_t port, uint8_t val);
int  dma_pair_read(dma_pair *p, uint16_t port, uint8_t *out);
int  dma_channel_unmasked(const dma_dev *d, unsigned ch);

/* Bus callbacks return 0 on success or -1 on failure. */

typedef int (*dma_bus_read_fn)(void *user, uint32_t phys, uint8_t *out);
typedef int (*dma_bus_write_fn)(void *user, uint32_t phys, uint8_t val);

/* Compute the current physical address without advancing the channel. */
uint32_t dma_channel_phys(const dma_dev *d, unsigned ch);

/* Read one byte and advance the channel. On failure return -1 and leave
 * *out unchanged. */
int dma_channel_read_byte(dma_dev *d, unsigned ch,
                          dma_bus_read_fn rd, void *user, uint8_t *out);

/* Read one transfer and return the byte count written to out (0, 1, or 2). */
unsigned dma_channel_read_transfer(dma_dev *d, unsigned ch, dma_bus_read_fn rd, void *user, uint8_t out[2]);

/* Write one transfer filled with a repeated sample byte. */
unsigned dma_channel_write_fill(dma_dev *d, unsigned ch, dma_bus_write_fn wr,
                                void *user, uint8_t byte);

/* Move bytes in an 8-bit device transfer. Pass only the bus callback for
 * the requested direction, which must match the programmed channel mode.
 * Stop at bus failure or terminal count, including in auto-initialize mode. */
size_t dma_channel_transfer_bytes(dma_dev *d, unsigned ch, dma_bus_read_fn rd,
                                  dma_bus_write_fn wr, void *user, uint8_t *buf,
                                  size_t len, int *terminal);

#endif /* BEBOX_DMA_H */
