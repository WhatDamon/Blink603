/* ATA/IDE task-file and PIO handling. The primary and secondary windows
 * use the same register layout (port & 7). */

#ifndef BEBOX_IDE_H
#define BEBOX_IDE_H

#include <stdint.h>
#include <stdio.h>

#include "disk/disk.h"

#define IDE_PORT_BASE   0x01f0u
#define IDE_PORT_COUNT  8u

/* Device control on write, alternate status on read. */
#define IDE_DEVCTL_PORT  0x03f6u
#define IDE_DEVCTL_PORT2 0x0376u

#define IDE_REG_DATA     0u
#define IDE_REG_ERROR    1u
#define IDE_REG_COUNT    2u
#define IDE_REG_LBA0     3u
#define IDE_REG_LBA1     4u
#define IDE_REG_LBA2     5u
#define IDE_REG_DRIVE    6u
#define IDE_REG_COMMAND  7u

#define IDE_STATUS_ERR   0x01u
#define IDE_STATUS_DRQ   0x08u
#define IDE_STATUS_DRDY  0x40u

#define IDE_CMD_READ     0x20u
#define IDE_CMD_WRITE    0x30u
#define IDE_CMD_FLUSH_CACHE 0xe7u
#define IDE_CMD_IDENTIFY 0xecu
#define IDE_CMD_READ_MULTIPLE 0xc4u
#define IDE_CMD_WRITE_MULTIPLE 0xc5u
#define IDE_SECTOR_BYTES 512u
#define IDE_MAX_MULTIPLE 16u

typedef struct {
    uint8_t error;        /* Write features, read error. */
    uint8_t count;
    uint8_t lba[3];
    int     lba_written;  /* Before the first LBA write, the low byte mirrors the sector count. */
    uint8_t drive;
    uint8_t status;       /* Read status, write command. */

    uint8_t cmd;
    uint32_t lba_addr;
    int      remaining;   /* Sector count reported as remaining in the command log. */

    uint8_t  buf[IDE_SECTOR_BYTES * IDE_MAX_MULTIPLE];
    unsigned buf_len;
    unsigned buf_pos;
    uint8_t multiple_sectors;

    bebox_disk *disk;
    int         present;

    unsigned    log_count;

    /* Routed to PIC IRQ14. A status read clears the request. */
    int         irq_pending;

    uint8_t     devctl;

    /* Preserve the requested -slowide state in checkpoints. The port
     * executes the guest's PIO loop for either setting. */
    int         slowide;
} ide_dev;

void ide_reset(ide_dev *d);

/* Attach caller-owned media. Pass NULL for an empty drive. */
void ide_attach(ide_dev *d, bebox_disk *disk);

/* Port accesses return 1 when claimed. */
int  ide_io_write(ide_dev *d, uint16_t port, uint8_t val, uint32_t pc);
int  ide_io_read(ide_dev *d, uint16_t port, uint8_t *out, uint32_t pc);

int  ide_claims(uint16_t port);

#endif /* BEBOX_IDE_H */
