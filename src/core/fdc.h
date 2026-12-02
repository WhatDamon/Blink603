/* 8272A / 82077 floppy-controller register interface. */
#ifndef BEBOX_FDC_H
#define BEBOX_FDC_H

#include <stdint.h>

#include "core/dma.h"
#include "disk/disk.h"

#define FDC_PORT_BASE  0x03f0u
#define FDC_PORT_COUNT 8u

#define FDC_MSR_RQM   0x80u   /* Data register ready. */
#define FDC_MSR_DIO   0x40u   /* Set for FDC-to-host transfers. */
#define FDC_MSR_NDMA  0x20u
#define FDC_MSR_CB    0x10u

typedef struct {
    uint8_t dor, dcr, tdr;
    uint8_t in_buf[16];
    unsigned in_len;
    uint8_t out_buf[16];
    unsigned out_len, out_pos;
    uint8_t cylinder[4];
    uint8_t sense_status;
    int irq_pending;
    uint32_t irq_delay;
    unsigned reset_sense;
    unsigned log_count;
    bebox_disk *disk;     /* Borrowed drive 0 image. */
    uint8_t disk_changed;
    uint8_t dma_pending;  /* A complete READ DATA/WRITE DATA is in in_buf. */
    uint8_t non_dma;      /* SPECIFY requested non-DMA operation. */
} fdc_dev;

void fdc_reset(fdc_dev *d);
void fdc_tick(fdc_dev *d, uint32_t clocks);

int fdc_accepts_media(const bebox_disk *disk);
/* Attach a supported drive 0 image. NULL or an unsupported image ejects it. */
void fdc_attach(fdc_dev *d, bebox_disk *disk);
/* Service a queued command after FDC port accesses or DMA programming. */
void fdc_run_dma(fdc_dev *d, dma_dev *dma, dma_bus_read_fn rd,
                 dma_bus_write_fn wr, void *user);

/* Port accesses return 1 when claimed. */
int  fdc_io_write(fdc_dev *d, uint16_t port, uint8_t val);
int  fdc_io_read(fdc_dev *d, uint16_t port, uint8_t *out);

int  fdc_claims(uint16_t port);

#endif /* BEBOX_FDC_H */
