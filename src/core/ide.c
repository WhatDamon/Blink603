#include "core/ide.h"

#include <string.h>

/* Match the original command log limit. */
#define IDE_LOG_MAX 400u

int ide_claims(uint16_t port)
{
    return port >= IDE_PORT_BASE && port < IDE_PORT_BASE + IDE_PORT_COUNT;
}

void ide_reset(ide_dev *d)
{
    memset(d, 0, sizeof(*d));

    d->status = 0x50;
    d->error  = 0x01;
    d->count  = 0x01;
    /* The reset value at the LBA-low port is a readback mirror. Commands
     * use the actual LBA, which starts at zero. */
    d->lba[0] = 0x00;
    d->lba[1] = 0x00;
    d->lba[2] = 0x00;
    d->drive  = 0x00;
    d->cmd    = 0x00;
}

void ide_attach(ide_dev *d, bebox_disk *disk)
{
    d->disk    = disk;
    d->present = (disk != NULL && disk->kind != BEBOX_MEDIA_NONE);
}

static uint32_t ide_lba_of(const ide_dev *d)
{
    const unsigned head = d->drive & 0xf;
    if (d->drive & 0x40) {
        return (uint32_t)d->lba[0] | ((uint32_t)d->lba[1] << 8) |
               ((uint32_t)d->lba[2] << 16) | ((uint32_t)head << 24);
    }
    const unsigned heads = d->disk && d->disk->heads ? d->disk->heads : 16;
    const unsigned track = d->disk && d->disk->sectors ? d->disk->sectors : 63;
    const unsigned cylinder = d->lba[1] | ((unsigned)d->lba[2] << 8);
    const unsigned sector = d->lba[0] ? d->lba[0] : 1;
    return (cylinder * heads + head) * track + sector - 1;
}

/* The disk is written once the guest has supplied the entire PIO buffer.
 * A write-protected or unavailable medium completes the command with ABRT. */
static int ide_flush_sector(ide_dev *d, uint32_t lba)
{
    if (!d->present || !bebox_disk_writable(d->disk)) return -1;
    const int64_t written = bebox_disk_write(d->disk, lba, d->buf, d->buf_len);
    return written == d->buf_len ? 0 : -1;
}

static unsigned ide_multiple_count(const ide_dev *d)
{
    return (unsigned)d->remaining < d->multiple_sectors ? (unsigned)d->remaining : d->multiple_sectors;
}

static void ide_update_address(ide_dev *d, uint32_t next)
{
    if (d->drive & 0x40) {
        d->lba[0] = (uint8_t)next;
        d->lba[1] = (uint8_t)(next >> 8);
        d->lba[2] = (uint8_t)(next >> 16);
        d->drive = (d->drive & 0xf0) | ((next >> 24) & 15);
    } else {
        const unsigned heads = d->disk && d->disk->heads ? d->disk->heads : 16;
        const unsigned track = d->disk && d->disk->sectors ? d->disk->sectors : 63;
        const unsigned cylinder = next / (heads * track);
        d->drive = (d->drive & 0xf0) | ((next / track % heads) & 15);
        d->lba[0] = (uint8_t)(next % track + 1);
        d->lba[1] = (uint8_t)cylinder;
        d->lba[2] = (uint8_t)(cylinder >> 8);
    }
    d->lba_written = 1;
}

static void ide_read_sector(ide_dev *d)
{
    d->buf_pos = d->buf_len = 0;
    d->irq_pending = !(d->devctl & 2);

    uint8_t error = 0x04; /* ABRT */
    if (d->present && d->disk && d->disk->block_size) {
        const unsigned block = d->disk->block_size;
        const unsigned length = block < IDE_SECTOR_BYTES ? block : IDE_SECTOR_BYTES;
        const uint64_t offset = (uint64_t)d->lba_addr * block;
        if (offset >= bebox_disk_logical_size(d->disk)) {
            error = 0x10; /* IDNF */
        } else if (bebox_disk_read(d->disk, d->lba_addr, d->buf, length) != length) {
            error = 0x40; /* UNC */
        } else {
            error = 0;
            d->buf_len = length;
        }
    }

    d->error = error;
    d->status = error ? 0x51 : 0x58;
    if (error) {
        d->remaining = 0;
        ide_update_address(d, d->lba_addr);
    }
}

static void ide_read_multiple(ide_dev *d)
{
    const unsigned sectors = ide_multiple_count(d);
    const unsigned length = sectors * IDE_SECTOR_BYTES;
    d->buf_len = d->buf_pos = 0;
    if (d->present && d->disk && d->disk->block_size == IDE_SECTOR_BYTES &&
        bebox_disk_read(d->disk, d->lba_addr, d->buf, length) == length) {
        d->remaining -= (int)sectors;
        d->buf_len = length;
        d->status = 0x58;
        ide_update_address(d, d->lba_addr + sectors - 1);
    } else {
        d->remaining = 0;
        d->status = 0x51;
        d->error = 0x10;
    }
    d->irq_pending = !(d->devctl & 2);
}

static void identify_word(ide_dev *d, unsigned word, uint16_t value)
{
    d->buf[word * 2] = (uint8_t)value;
    d->buf[word * 2 + 1] = (uint8_t)(value >> 8);
}

static void identify_string(ide_dev *d, unsigned word, unsigned words, const char *text)
{
    const size_t length = strlen(text);
    for (unsigned i = 0; i < words; i++) {
        const unsigned offset = i * 2;
        const unsigned first = offset < length ? (unsigned char)text[offset] : ' ';
        const unsigned second = offset + 1 < length ? (unsigned char)text[offset + 1] : ' ';
        identify_word(d, word + i, (uint16_t)(first << 8 | second));
    }
}

static void ide_identify(ide_dev *d)
{
    const bebox_disk *disk = d->disk;
    const uint32_t sectors = disk ? (uint32_t)disk->blocks : 0;
    const unsigned heads = disk ? disk->heads : 16;
    const unsigned track = disk ? disk->sectors : 63;
    const unsigned cylinders = disk ? disk->cylinders : 1;
    unsigned current_cylinders = heads && track ? sectors / (heads * track) : 0;
    if (current_cylinders > 0xffff) current_cylinders = 0xffff;
    const uint32_t chs_capacity = current_cylinders * heads * track;
    char serial[16];
    snprintf(serial, sizeof serial, "BB%08X", sectors);

    memset(d->buf, 0, sizeof d->buf);
    identify_word(d, 0, 0x40);
    identify_word(d, 1, (uint16_t)cylinders);
    identify_word(d, 3, (uint16_t)heads);
    identify_word(d, 4, (uint16_t)(track * 512));
    identify_word(d, 5, 512);
    identify_word(d, 6, (uint16_t)track);
    identify_string(d, 10, 10, serial);
    identify_word(d, 20, 3);
    identify_word(d, 21, 512);
    identify_string(d, 23, 4, "1.0");
    identify_string(d, 27, 20, "BEBOX EMULATED DISK");
    identify_word(d, 47, 0x8010);
    identify_word(d, 49, 0x200);
    identify_word(d, 51, 0x200);
    identify_word(d, 53, 1);
    identify_word(d, 54, (uint16_t)current_cylinders);
    identify_word(d, 55, (uint16_t)heads);
    identify_word(d, 56, (uint16_t)track);
    identify_word(d, 57, (uint16_t)chs_capacity);
    identify_word(d, 58, (uint16_t)(chs_capacity >> 16));
    identify_word(d, 60, (uint16_t)sectors);
    identify_word(d, 61, (uint16_t)(sectors >> 16));
    identify_word(d, 80, 6);
    if (bebox_disk_writable(disk) && disk->fh)
        identify_word(d, 83, 0x5000); /* Valid command set, FLUSH CACHE. */
}

static void ide_complete(ide_dev *d, int success)
{
    d->remaining = 0;
    d->buf_pos = d->buf_len = 0;
    d->error = success ? 0 : 4; /* ABRT */
    d->status = success ? 0x50 : 0x51;
    d->irq_pending = !(d->devctl & 2);
}

static void ide_execute(ide_dev *d, uint8_t cmd, uint32_t pc)
{
    const unsigned drive_idx = (d->drive >> 4) & 1;
    uint32_t count = d->count;
    if (count == 0) count = 0x100;

    d->cmd  = cmd;
    d->lba_addr = ide_lba_of(d);

    /* 'ide: drive %d cmd %02x lba %u count %d' */
    if (d->log_count < IDE_LOG_MAX) {
        d->log_count++;
        fprintf(stderr, "ide: drive %d cmd %02x lba %u count %d\n",
                drive_idx, cmd, d->lba_addr, (int)count);
    }

    switch (cmd) {
    case 0xc6: /* SET MULTIPLE MODE */
        if (d->count <= IDE_MAX_MULTIPLE && (d->count & (d->count - 1)) == 0) {
            d->multiple_sectors = d->count;
            ide_complete(d, 1);
            break;
        }
        /* fall through */
    case IDE_CMD_READ_MULTIPLE:
    case IDE_CMD_WRITE_MULTIPLE:
        if (cmd == 0xc6 || !d->present || !d->multiple_sectors) {
            ide_complete(d, 0);
            break;
        }
        d->remaining = (int)count;
        if (cmd == IDE_CMD_READ_MULTIPLE) ide_read_multiple(d);
        else {
            d->status = 0x58;
            d->buf_pos = 0;
            d->buf_len = ide_multiple_count(d) * IDE_SECTOR_BYTES;
        }
        break;
    case 0x21:
    case IDE_CMD_READ:
        /* The first sector is already buffered, so the READ log reports count - 1. */
        d->remaining = (int)count - 1;
        ide_read_sector(d);
        break;

    case 0x31:
    case IDE_CMD_WRITE:
        /* WRITE reports the full count until the guest supplies the first sector. */
        d->remaining = (int)count;
        memset(d->buf, 0, sizeof(d->buf));
        d->buf_len = 512;
        d->buf_pos = 0;
        d->status = 0x58;
        d->irq_pending = !(d->devctl & 2);
        break;

    case IDE_CMD_FLUSH_CACHE:
        ide_complete(d, d->present && bebox_disk_sync(d->disk) == 0);
        break;

    case 0xef: /* SET FEATURES: select default PIO or PIO 0 through 2. */
        ide_complete(d, d->present && d->error == 3 &&
                        (d->count <= 1 || (d->count >= 8 && d->count <= 10)));
        break;

    case IDE_CMD_IDENTIFY:
        d->remaining = 0;
        ide_identify(d);
        d->buf_len = 512;
        d->buf_pos = 0;
        d->status = 0x58;
        d->irq_pending = !(d->devctl & 2);
        break;

    case 0xa1: /* The emulated ATA slot does not provide ATAPI IDENTIFY. */
        ide_complete(d, 0);
        break;

    default:
        if (d->present) {
            ide_complete(d, 0);
        } else {
            /* Preserve empty-slot probe readback without raising an IRQ. */
            d->remaining = 0;
            d->status = 0x50;
            d->error = 0;
        }
        if (d->log_count < IDE_LOG_MAX) {
            d->log_count++;
            fprintf(stderr, "ide: unsupported command %02x\n", cmd);
        }
        return;
    }

    (void)pc;
}

int ide_io_write(ide_dev *d, uint16_t port, uint8_t val, uint32_t pc)
{
    if (port == IDE_DEVCTL_PORT || port == IDE_DEVCTL_PORT2) {
        if ((val & 4) && !(d->devctl & 4)) {
            d->status = 0x80;
        } else if (!(val & 4) && (d->devctl & 4)) {
            bebox_disk *disk = d->disk;
            const int slowide = d->slowide;
            const unsigned log_count = d->log_count;
            ide_reset(d);
            ide_attach(d, disk);
            d->slowide = slowide;
            d->log_count = log_count;
            d->drive = 0xa0;
        }
        if (val & 2) d->irq_pending = 0;
        d->devctl = val;
        return 1;
    }

    if (!ide_claims(port)) return 0;

    switch (port & 7u) {
    case IDE_REG_DATA:
        if (d->cmd == IDE_CMD_WRITE_MULTIPLE && d->remaining > 0 && d->buf_pos < d->buf_len) {
            d->buf[d->buf_pos++] = val;
            if (d->buf_pos == d->buf_len) {
                const unsigned sectors = d->buf_len / IDE_SECTOR_BYTES;
                if (!d->disk || (uint64_t)d->lba_addr + sectors > d->disk->blocks ||
                    ide_flush_sector(d, d->lba_addr) != 0) {
                    d->remaining = 0;
                    d->status = 0x51;
                    d->error = 4;
                } else {
                    d->remaining -= (int)sectors;
                    d->lba_addr += sectors;
                    ide_update_address(d, d->lba_addr - 1);
                    if (d->remaining) {
                        d->buf_pos = 0;
                        d->buf_len = ide_multiple_count(d) * IDE_SECTOR_BYTES;
                    } else d->status = 0x50;
                }
                d->irq_pending = !(d->devctl & 2);
            }
            break;
        }
        if ((d->cmd == IDE_CMD_WRITE || d->cmd == 0x31) && d->remaining > 0 && d->buf_pos < d->buf_len) {
            d->buf[d->buf_pos++] = val;
            if (d->buf_pos == d->buf_len) {
                if (ide_flush_sector(d, d->lba_addr) != 0) {
                    d->remaining = 0;
                    d->status = IDE_STATUS_DRDY | IDE_STATUS_ERR | 0x10;
                    d->error = 4; /* ABRT */
                } else if (--d->remaining == 0) {
                    d->status = IDE_STATUS_DRDY | 0x10;
                } else {
                    d->lba_addr++;
                    d->buf_pos = 0;
                    memset(d->buf, 0, sizeof d->buf);
                }
                d->irq_pending = !(d->devctl & 2);
            }
        }
        break;

    case IDE_REG_ERROR:
        d->error = val;          /* features */
        break;

    case IDE_REG_COUNT:
        d->count = val;
        break;

    case IDE_REG_LBA0:
    case IDE_REG_LBA1:
    case IDE_REG_LBA2:
        d->lba[(port & 7u) - IDE_REG_LBA0] = val;
        d->lba_written = 1;
        break;

    case IDE_REG_DRIVE:
        /* The original forces bits 7 and 5 high on drive/head writes. */
        d->drive = (uint8_t)(val | 0xa0u);
        break;

    case IDE_REG_COMMAND:
        ide_execute(d, val, pc);
        break;

    default:
        break;
    }

    return 1;
}

int ide_io_read(ide_dev *d, uint16_t port, uint8_t *out, uint32_t pc)
{
    if (!ide_claims(port)) return 0;

    (void)pc;

    switch (port & 7u) {
    case IDE_REG_DATA:
        /* Older native saves can be parked at an exhausted sector. */
        if (d->buf_pos == d->buf_len && d->remaining > 0 &&
            (d->cmd == IDE_CMD_READ || d->cmd == 0x21)) {
            d->remaining--;
            d->lba_addr++;
            ide_read_sector(d);
        }
        if (!(d->status & IDE_STATUS_DRQ) || d->cmd == IDE_CMD_WRITE || d->cmd == 0x31 ||
            d->cmd == IDE_CMD_WRITE_MULTIPLE || d->buf_pos >= d->buf_len) {
            *out = 0xff;
            break;
        }
        *out = d->buf[d->buf_pos++];
        if (d->buf_pos == d->buf_len) {
            if (d->remaining > 0 && d->cmd == IDE_CMD_READ_MULTIPLE) {
                d->lba_addr += d->buf_len / IDE_SECTOR_BYTES;
                ide_read_multiple(d);
            } else if (d->remaining > 0 && (d->cmd == IDE_CMD_READ || d->cmd == 0x21)) {
                d->remaining--;
                d->lba_addr++;
                ide_read_sector(d);
            } else {
                d->status = 0x50;
            }
        }
        break;

    case IDE_REG_ERROR:
        *out = d->error;
        break;

    case IDE_REG_COUNT:
        *out = d->count;
        break;

    case IDE_REG_LBA0:
    case IDE_REG_LBA1:
    case IDE_REG_LBA2: {
        const unsigned i = (port & 7u) - IDE_REG_LBA0;
        /* Until first written, the LBA-low register mirrors the sector count. */
        if (i == 0 && !d->lba_written) {
            *out = d->count;
        } else {
            *out = d->lba[i];
        }
        break;
    }

    case IDE_REG_DRIVE:
        *out = d->drive;
        break;

    case IDE_REG_COMMAND:
        *out = d->status;
        /* Reading status clears the ATA interrupt. The machine then lowers IRQ14. */
        d->irq_pending = 0;
        break;

    default:
        *out = 0xff;
        break;
    }

    return 1;
}
