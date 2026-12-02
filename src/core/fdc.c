/* 82077-compatible floppy commands and drive 0 raw media. */
#include "core/fdc.h"

#include <stdio.h>
#include <string.h>

#define FDC_LOG_MAX 40

enum {
    DOR_SELECT = 3,
    DOR_RESET = 4,
    DOR_DMA_IRQ = 8,
    DOR_MOTOR0 = 0x10,
    FDC_DMA_CHANNEL = 2,
    FDC_SECTOR_SIZE = 512,
    FDC_SECTOR_CODE = 2,
    ST0_ABNORMAL = 0x40,
    ST1_MISSING_MARK = 0x01,
    ST1_NOT_WRITABLE = 0x02,
    ST1_NO_DATA = 0x04,
    ST1_OVERRUN = 0x10,
    ST1_DATA_ERROR = 0x20,
    ST1_END_OF_CYLINDER = 0x80,
};

typedef struct {
    uint8_t cylinders, sectors, rate;
} floppy_geometry;

/* The supported raw formats have two heads and 512-byte sectors. */
static const floppy_geometry floppy_formats[] = {
    {40, 9, 2}, {80, 9, 2}, {80, 15, 0}, {80, 18, 0}, {80, 36, 3},
};

static const floppy_geometry *fdc_geometry(const bebox_disk *disk)
{
    if (!disk || disk->kind != BEBOX_MEDIA_DISK || disk->block_size != FDC_SECTOR_SIZE ||
        disk->data_offset || disk->logical_offset || (!disk->fh && !disk->memory))
        return NULL;

    for (unsigned i = 0; i < sizeof floppy_formats / sizeof floppy_formats[0]; ++i) {
        const floppy_geometry *g = &floppy_formats[i];
        if (disk->size_bytes == g->cylinders * 2u * g->sectors * FDC_SECTOR_SIZE)
            return g;
    }
    return NULL;
}

int fdc_accepts_media(const bebox_disk *disk)
{
    return fdc_geometry(disk) != NULL;
}

enum {
    CMD_READ_TRACK = 0x02,
    CMD_SPECIFY = 0x03,
    CMD_SENSE_DRIVE = 0x04,
    CMD_WRITE_DATA = 0x05,
    CMD_READ_DATA = 0x06,
    CMD_RECALIBRATE = 0x07,
    CMD_SENSE_INT = 0x08,
    CMD_WRITE_DELETED = 0x09,
    CMD_READ_ID = 0x0a,
    CMD_READ_DELETED = 0x0c,
    CMD_FORMAT_TRACK = 0x0d,
    CMD_DUMPREG = 0x0e,
    CMD_SEEK = 0x0f,
    CMD_VERSION = 0x10,
    CMD_PERPENDICULAR = 0x12,
    CMD_CONFIGURE = 0x13,
    CMD_LOCK = 0x14,
};

static unsigned command_size(uint8_t opcode)
{
    switch (opcode) {
    case CMD_READ_TRACK:
    case CMD_WRITE_DATA:
    case CMD_READ_DATA:
    case CMD_WRITE_DELETED:
    case CMD_READ_DELETED:
        return 9;
    case CMD_SPECIFY:
    case CMD_SEEK:
        return 3;
    case CMD_SENSE_DRIVE:
    case CMD_RECALIBRATE:
    case CMD_READ_ID:
    case CMD_PERPENDICULAR:
        return 2;
    case CMD_FORMAT_TRACK:
        return 6;
    case CMD_CONFIGURE:
        return 4;
    default:
        return 1;
    }
}

void fdc_reset(fdc_dev *d)
{
    memset(d, 0, sizeof(*d));
}

/* DOR and DSR reset the command/result phases while retaining drive positions. */
static void fdc_reset_command(fdc_dev *d)
{
    d->in_len = d->out_len = d->out_pos = 0;
    d->dma_pending = d->non_dma = 0;
    d->irq_delay = 1000;
    d->reset_sense = 4;
    d->sense_status = 0xc0;
}

void fdc_tick(fdc_dev *d, uint32_t clocks)
{
    if (!d->irq_delay) return;
    if (clocks < d->irq_delay) {
        d->irq_delay -= clocks;
    } else {
        d->irq_delay = 0;
        if ((d->reset_sense || (d->sense_status & 0xe0) == 0x20) && (d->dor & DOR_DMA_IRQ))
            d->irq_pending = 1;
    }
}

int fdc_claims(uint16_t port)
{
    return port >= FDC_PORT_BASE && port < FDC_PORT_BASE + FDC_PORT_COUNT;
}

static uint8_t fdc_msr(const fdc_dev *d)
{
    if (d->out_len) return FDC_MSR_RQM | FDC_MSR_DIO | FDC_MSR_CB;
    if (d->dma_pending) return FDC_MSR_CB;
    if (d->in_len) return FDC_MSR_RQM | FDC_MSR_CB;
    return FDC_MSR_RQM;
}

static int fdc_drive0_selected(const fdc_dev *d)
{
    return (d->dor & (DOR_SELECT | DOR_MOTOR0)) == DOR_MOTOR0;
}

static int fdc_drive0_ready(const fdc_dev *d)
{
    return (d->dor & DOR_RESET) && fdc_drive0_selected(d);
}

static void fdc_media_result(fdc_dev *d, uint8_t st0, uint8_t st1,
                             uint8_t c, uint8_t h, uint8_t r, uint8_t n)
{
    const uint8_t result[] = {st0, st1, 0, c, h, r, n};
    memcpy(d->out_buf, result, sizeof result);
    d->out_pos = 0;
    d->out_len = sizeof result;
    d->in_len = d->dma_pending = 0;
    d->irq_pending = (d->dor & DOR_DMA_IRQ) != 0;
}

static void fdc_data_error(fdc_dev *d, uint8_t st1)
{
    fdc_media_result(d, ST0_ABNORMAL | ((d->in_buf[3] & 1) << 2), st1,
                     d->in_buf[2], d->in_buf[3], d->in_buf[4], d->in_buf[5]);
}

void fdc_attach(fdc_dev *d, bebox_disk *disk)
{
    if (!fdc_accepts_media(disk)) disk = NULL;
    if (d->disk || disk) d->disk_changed = 1;
    if (d->dma_pending) fdc_data_error(d, ST1_MISSING_MARK);
    d->disk = disk;
}

static uint8_t fdc_data_status(const fdc_dev *d, const floppy_geometry *g, int writing)
{
    if (!g || !fdc_drive0_ready(d) || (d->dcr & 3) != g->rate)
        return ST1_MISSING_MARK;
    if (d->non_dma || d->in_buf[2] >= g->cylinders ||
        d->in_buf[3] > 1 || ((d->in_buf[1] >> 2) & 1) != d->in_buf[3] ||
        d->in_buf[4] == 0 || d->in_buf[4] > g->sectors ||
        d->in_buf[5] != FDC_SECTOR_CODE || d->in_buf[6] < d->in_buf[4])
        return ST1_NO_DATA;
    if (writing && !bebox_disk_writable(d->disk))
        return ST1_NOT_WRITABLE;
    return 0;
}

void fdc_run_dma(fdc_dev *d, dma_dev *dma, dma_bus_read_fn rd,
                 dma_bus_write_fn wr, void *user)
{
    if (!d->dma_pending) return;

    const uint8_t cmd = d->in_buf[0];
    const uint8_t opcode = cmd & 0x1f;
    if (d->in_len != command_size(opcode) || (d->in_buf[1] & DOR_SELECT) ||
        (opcode != CMD_READ_DATA && opcode != CMD_WRITE_DATA)) {
        d->in_len = d->dma_pending = 0;
        return;
    }

    const floppy_geometry *g = fdc_geometry(d->disk);
    const int writing = opcode == CMD_WRITE_DATA;
    uint8_t st1 = fdc_data_status(d, g, writing);
    if (st1) {
        fdc_data_error(d, st1);
        return;
    }
    if (!(d->dor & DOR_DMA_IRQ) || !dma || !dma_channel_unmasked(dma, FDC_DMA_CHANNEL))
        return;

    uint8_t c = d->in_buf[2], h = d->in_buf[3], r = d->in_buf[4];
    const uint8_t st0 = h << 2;
    const uint8_t eot = d->in_buf[6];
    const int multi_track = (cmd & 0x80) != 0;
    uint8_t sector[FDC_SECTOR_SIZE];

    for (;;) {
        if (r > g->sectors) {
            st1 = ST1_NO_DATA;
            break;
        }
        const uint64_t lba = (c * 2u + h) * g->sectors + r - 1;
        if (!writing && bebox_disk_read(d->disk, lba, sector, sizeof sector) != sizeof sector) {
            st1 = ST1_DATA_ERROR;
            break;
        }

        int terminal;
        const size_t moved = dma_channel_transfer_bytes(dma, FDC_DMA_CHANNEL,
            writing ? rd : NULL, writing ? NULL : wr, user, sector, sizeof sector, &terminal);
        /* A read can end on TC mid-sector. Commit writes only for full sectors. */
        if (moved != sizeof sector && (!terminal || writing)) {
            st1 = ST1_OVERRUN;
            break;
        }
        if (writing && bebox_disk_write(d->disk, lba, sector, sizeof sector) != sizeof sector) {
            st1 = ST1_DATA_ERROR;
            break;
        }

        if (r < eot) {
            ++r;
        } else {
            r = 1;
            if (multi_track && h == 0) {
                h = 1;
            } else {
                ++c;
                if (multi_track) h = 0;
                if (!terminal) st1 = ST1_END_OF_CYLINDER;
            }
        }
        if (terminal || st1) break;
    }
    fdc_media_result(d, st0 | (st1 ? ST0_ABNORMAL : 0), st1, c, h, r, FDC_SECTOR_CODE);
}

static void fdc_exec(fdc_dev *d)
{
    const uint8_t cmd = d->in_buf[0];
    const uint8_t opcode = cmd & 0x1f;
    const uint8_t drive = d->in_buf[1] & 3;

    const floppy_geometry *g = drive == 0 ? fdc_geometry(d->disk) : NULL;
    switch (opcode) {
    case CMD_READ_TRACK:
    case CMD_WRITE_DATA:
    case CMD_READ_DATA:
    case CMD_READ_ID:
    case CMD_WRITE_DELETED:
    case CMD_READ_DELETED:
    case CMD_FORMAT_TRACK:
        if (g && (opcode == CMD_WRITE_DATA || opcode == CMD_READ_DATA)) {
            const uint8_t st1 = fdc_data_status(d, g, opcode == CMD_WRITE_DATA);
            if (st1) fdc_data_error(d, st1);
            else d->dma_pending = 1;
            break;
        }
        if (g && opcode == CMD_READ_ID) {
            const uint8_t h = (d->in_buf[1] >> 2) & 1;
            const uint8_t c = d->cylinder[0];
            if (!fdc_drive0_ready(d))
                fdc_media_result(d, ST0_ABNORMAL | (h << 2), ST1_MISSING_MARK, c, h, 0, FDC_SECTOR_CODE);
            else if (c >= g->cylinders)
                fdc_media_result(d, ST0_ABNORMAL | (h << 2), ST1_NO_DATA, c, h, 0, FDC_SECTOR_CODE);
            else
                fdc_media_result(d, h << 2, 0, c, h, 1, FDC_SECTOR_CODE);
            break;
        }
        /* Preserve the original result, including stale CHRN latches. */
        fdc_media_result(d, ST0_ABNORMAL | drive, ST1_MISSING_MARK,
                         d->in_buf[2], d->in_buf[3], d->in_buf[4], d->in_buf[5]);
        break;

    case CMD_SENSE_DRIVE:
        d->out_buf[0] = 0x20 | drive | (d->cylinder[drive] == 0 ? 0x10 : 0);
        if (g) {
            d->out_buf[0] = (d->out_buf[0] & 0x10) | (d->in_buf[1] & 4) | 8 |
                            (fdc_drive0_ready(d) ? 0x20 : 0) |
                            (bebox_disk_writable(d->disk) ? 0 : 0x40);
        }
        d->out_len = 1;
        break;

    case CMD_RECALIBRATE:
    case CMD_SEEK: {
        const uint8_t target = opcode == CMD_SEEK ? d->in_buf[2] : 0;
        if (g && fdc_drive0_ready(d) && target != d->cylinder[drive])
            d->disk_changed = 0;
        /* Seek completion must be able to raise a fresh IRQ edge. */
        d->irq_pending = 0;
        d->cylinder[drive] = target;
        d->sense_status = 0x20 | drive;
        d->irq_delay = 20000;
        break;
    }

    case CMD_SENSE_INT:
        d->irq_pending = 0;
        if (d->reset_sense) {
            const uint8_t reset_drive = (uint8_t)(4 - d->reset_sense--);
            d->out_buf[0] = 0xc0 | reset_drive;
            d->out_buf[1] = d->cylinder[reset_drive];
            d->out_len = 2;
        } else if (d->sense_status) {
            d->out_buf[0] = d->sense_status;
            d->out_buf[1] = d->cylinder[d->sense_status & 3];
            d->out_len = 2;
            d->sense_status = 0;
        } else {
            d->out_buf[0] = 0x80;
            d->out_len = 1;
        }
        break;

    case CMD_DUMPREG:
        memcpy(d->out_buf, d->cylinder, sizeof d->cylinder);
        memset(d->out_buf + sizeof d->cylinder, 0, 10 - sizeof d->cylinder);
        d->out_len = 10;
        break;

    case CMD_VERSION:
        d->out_buf[0] = 0x90;
        d->out_len = 1;
        break;

    case CMD_LOCK:
        d->out_buf[0] = (cmd >> 3) & 0x10;
        d->out_len = 1;
        break;

    case CMD_SPECIFY:
        d->non_dma = d->in_buf[2] & 1;
        break;

    case CMD_PERPENDICULAR:
    case CMD_CONFIGURE:
        break;

    default:
        d->out_buf[0] = 0x80;
        d->out_len = 1;
        break;
    }

    if (d->log_count < FDC_LOG_MAX) {
        d->log_count++;
        fprintf(stderr, "fdc: cmd %02x -> %u result bytes\n", cmd, d->out_len);
    }
    if (!d->dma_pending) d->in_len = 0;
}

int fdc_io_write(fdc_dev *d, uint16_t port, uint8_t val)
{
    if (!fdc_claims(port)) return 0;

    const unsigned offset = port - FDC_PORT_BASE;
    switch (offset) {
    case 2: {
        const int releasing_reset = (val & DOR_RESET) && !(d->dor & DOR_RESET);
        d->dor = val;
        if (releasing_reset) fdc_reset_command(d);
        if (!(val & DOR_RESET)) {
            if (d->dma_pending) d->in_len = d->dma_pending = 0;
            d->irq_pending = 0;
        }
        break;
    }
    case 3:
        d->tdr = val;
        break;
    case 4:
        d->dcr = val & 3;
        if (val & 0x80) fdc_reset_command(d);
        break;
    case 5:
        if (!d->out_len && !d->dma_pending && d->in_len < sizeof d->in_buf) {
            d->in_buf[d->in_len++] = val;
            if (d->in_len >= command_size(d->in_buf[0] & 0x1f))
                fdc_exec(d);
        }
        break;
    case 7:
        d->dcr = val;
        break;
    default:
        break;
    }
    fprintf(stderr, "fdc: write %u = %02x\n", offset, val);
    return 1;
}

int fdc_io_read(fdc_dev *d, uint16_t port, uint8_t *out)
{
    if (!fdc_claims(port)) return 0;

    const unsigned offset = port - FDC_PORT_BASE;
    *out = 0xff;
    switch (offset) {
    case 2:
        *out = d->dor;
        break;
    case 3:
        *out = d->tdr;
        break;
    case 4:
        *out = fdc_msr(d);
        break;
    case 5:
        if (d->out_pos < d->out_len) {
            *out = d->out_buf[d->out_pos++];
            d->irq_pending = 0;
            if (d->out_pos == d->out_len)
                d->out_pos = d->out_len = 0;
        }
        break;
    case 7:
        *out = d->disk_changed && fdc_drive0_selected(d) ? 0x80 : 0;
        break;
    default:
        break;
    }
    fprintf(stderr, "fdc: read %u = %02x\n", offset, *out);
    return 1;
}
