/* NCR53C810 register, SCRIPTS and target command emulation. */

#include "core/scsi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCSI_LOG_MAX 40

#define SCSI_GOOD        0x00u
#define SCSI_CHECK_COND  0x02u

/* sense key */
#define SENSE_NOT_READY       0x02u
#define SENSE_MEDIUM_ERROR    0x03u
#define SENSE_ILLEGAL_REQUEST 0x05u
#define SENSE_UNIT_ATTENTION  0x06u
#define SENSE_DATA_PROTECT    0x07u

/* cdb[0] */
#define CMD_TEST_UNIT_READY 0x00u
#define CMD_REQUEST_SENSE   0x03u
#define CMD_READ6           0x08u
#define CMD_WRITE6          0x0au
#define CMD_INQUIRY         0x12u
#define CMD_MODE_SELECT6    0x15u
#define CMD_MODE_SENSE6     0x1au
#define CMD_START_STOP      0x1bu
#define CMD_PREVENT_ALLOW   0x1eu
#define CMD_READ_CAPACITY   0x25u
#define CMD_READ10          0x28u
#define CMD_WRITE10         0x2au
#define CMD_WRITE_VERIFY10  0x2eu
#define CMD_READ_TOC        0x43u
#define CMD_MODE_SELECT10   0x55u
#define CMD_MODE_SENSE10    0x5au

void scsi_reset(scsi_bus *b)
{
    memset(b, 0, sizeof(*b));
    b->ctrl.sel_id = b->ctrl.phase = -1;
    b->ctrl.reg[0x1b] = 0x10;
    b->ctrl.status = SCSI_GOOD;
}

static void release_write_buffer(scsi_ctrl *c)
{
    free(c->write_buffer);
    c->write_buffer = NULL;
}

static void discard_transfer(scsi_ctrl *c)
{
    release_write_buffer(c);
    c->data_len = c->data_pos = 0;
    c->transfer_disk = NULL;
    c->data_out = 0;
}

static void ncr_disconnect(scsi_ctrl *c)
{
    discard_transfer(c);
    c->cdb_got = 0;
    c->phase = c->sel_id = -1;
    c->atn = c->message_reject_pending = 0;
    c->disconnect_pending = 0;
}

void scsi_free(scsi_bus *b)
{
    discard_transfer(&b->ctrl);
}

void scsi_set_dma_ram(scsi_bus *b, uint8_t *ram, uint32_t size)
{
    b->dma_ram = ram;
    b->dma_size = size;
}

/* Use the I/O address in BAR0. An unprogrammed BAR (zero or all ones)
 * selects the fixed fallback base. */
uint32_t scsi_win_base(const scsi_bus *b)
{
    if (!b->ctrl.io_base) return SCSI_IO_BASE;
    return b->ctrl.io_base & 0xfffffffcu;
}

int scsi_claims(uint16_t port)
{
    /* Callers without PCI bus context use the fallback window. */
    return port >= SCSI_IO_BASE && port < SCSI_IO_BASE + SCSI_WINDOW_SIZE;
}

int scsi_claims_bus(const scsi_bus *b, uint16_t port)
{
    const uint32_t wb = scsi_win_base(b);
    return port >= wb && port < wb + SCSI_WINDOW_SIZE;
}

void scsi_set_io_bar(scsi_bus *b, uint32_t bar0, uint16_t cmd)
{
    if (!b) return;
    b->ctrl.io_base    = bar0;
    b->ctrl.io_enabled = (cmd & 0x1u) ? 1 : 0;
}

void scsi_attach(scsi_bus *b, int id, bebox_disk *disk)
{
    if (id < 0 || id >= SCSI_MAX_ID) return;
    b->tgt[id].disk = disk;
    b->tgt[id].present = 1;
    b->tgt[id].media_present = 1;
    b->tgt[id].media_changed = 0;
    b->tgt[id].sense = (scsi_sense_code){0};
}

int scsi_change_cd(scsi_bus *b, int id, bebox_disk *disk)
{
    if (id < 0 || id >= SCSI_MAX_ID) return -1;
    scsi_target *target = &b->tgt[id];
    if (!target->present || !target->disk || target->disk->kind != BEBOX_MEDIA_CDROM ||
        (disk && disk->kind != BEBOX_MEDIA_CDROM) ||
        (b->ctrl.sel_id == id && b->ctrl.phase >= 0)) return -1;

    if (disk) target->disk = disk;
    target->media_present = disk != NULL;
    target->media_changed = 1;
    return 0;
}

static void scsi_format_sense(scsi_ctrl *c, scsi_sense_code sense)
{
    memset(c->sense, 0, sizeof c->sense);
    c->sense[0] = 0x70;
    c->sense[2] = sense.key;
    c->sense[7] = 10;
    c->sense[12] = sense.asc;
    c->sense[13] = sense.ascq;
    c->sense_len = sizeof c->sense;
}

static void scsi_store_sense(scsi_bus *b, scsi_sense_code sense)
{
    const int id = b->ctrl.sel_id;
    if (id >= 0 && id < SCSI_MAX_ID) b->tgt[id].sense = sense;
    scsi_format_sense(&b->ctrl, sense);
}

static void scsi_sense_ok(scsi_bus *b)
{
    scsi_store_sense(b, (scsi_sense_code){0});
}

static void scsi_sense_error(scsi_bus *b, uint8_t key, uint8_t asc, uint8_t ascq)
{
    scsi_store_sense(b, (scsi_sense_code){key, asc, ascq});
    b->ctrl.status = SCSI_CHECK_COND;
}

static uint32_t scsi_xfer_len10(const uint8_t *cdb)
{
    return ((uint32_t)cdb[7] << 8) | cdb[8];
}

static uint32_t scsi_lba10(const uint8_t *cdb)
{
    return ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) |
           ((uint32_t)cdb[4] << 8) | cdb[5];
}

static uint32_t scsi_xfer_len6(const uint8_t *cdb)
{
    return cdb[4] ? cdb[4] : 256u;
}

static uint32_t scsi_lba6(const uint8_t *cdb)
{
    return ((uint32_t)(cdb[1] & 0x1f) << 16) | ((uint32_t)cdb[2] << 8) | cdb[3];
}

int scsi_disk_write_valid(const scsi_ctrl *c, const bebox_disk *disk)
{
    const int six_byte = c->cdb[0] == CMD_WRITE6 && c->cdb_len == 6;
    const int ten_byte = c->cdb_len == 10 &&
        (c->cdb[0] == CMD_WRITE10 || c->cdb[0] == CMD_WRITE_VERIFY10);
    if ((!six_byte && !ten_byte) ||
        !c->data_out || !c->data_len ||
        !bebox_disk_writable(disk) || !disk->block_size || disk->block_size > sizeof c->data)
        return 0;

    const uint32_t lba = six_byte ? scsi_lba6(c->cdb) : scsi_lba10(c->cdb);
    const uint32_t blocks = six_byte ? scsi_xfer_len6(c->cdb) : scsi_xfer_len10(c->cdb);
    return c->transfer_lba == lba && blocks * disk->block_size == c->data_len &&
           (uint64_t)lba + blocks <= disk->blocks;
}

int scsi_stage_disk_write(scsi_ctrl *c)
{
    if (c->write_buffer || c->data_pos >= c->data_len ||
        !scsi_disk_write_valid(c, c->transfer_disk)) return -1;
    c->write_buffer = malloc(c->data_len);
    return c->write_buffer ? 0 : -1;
}

static int scsi_disc_lbas(const bebox_disk *disk)
{
    /* A remapped boot volume uses the cooked view for every guest LBA. */
    return !disk->logical_offset && disk->block_size == 2048 &&
           bebox_disk_cd_track_count(disk) != 0;
}

static uint64_t scsi_disk_blocks(const bebox_disk *disk)
{
    return scsi_disc_lbas(disk) ? bebox_disk_cd_leadout(disk) : disk->blocks;
}

static int64_t scsi_disk_read(bebox_disk *disk, uint64_t lba, void *buf, size_t len)
{
    if (scsi_disc_lbas(disk)) return bebox_disk_cd_read(disk, lba, buf, len);
    return bebox_disk_read(disk, lba, buf, len);
}

static void mode_sense(scsi_bus *b, const scsi_target *target, int long_header)
{
    scsi_ctrl *c = &b->ctrl;
    const uint8_t *cmd = c->cdb;
    const bebox_disk *disk = target ? target->disk : NULL;
    const int optical = disk && disk->kind == BEBOX_MEDIA_CDROM;
    const uint64_t blocks = disk && target->media_present ? scsi_disk_blocks(disk) : 0;
    const uint32_t block_size = disk ? disk->block_size : 512u;
    const unsigned header = long_header ? 8 : 4;
    const unsigned descriptor = cmd[1] & 8 ? 0 : 8;
    const unsigned page = cmd[2] & 0x3f;
    unsigned length = header + descriptor;
    uint8_t *d = c->data;
    memset(d, 0, 76);

    if (descriptor) {
        const uint32_t count = blocks > 0xffffffu ? 0xffffffu : (uint32_t)blocks;
        d[header + 1] = (uint8_t)(count >> 16);
        d[header + 2] = (uint8_t)(count >> 8);
        d[header + 3] = (uint8_t)count;
        d[header + 5] = (uint8_t)(block_size >> 16);
        d[header + 6] = (uint8_t)(block_size >> 8);
        d[header + 7] = (uint8_t)block_size;
    }

    if (optical && (page == 0x0e || page == 0x3f)) {
        static const uint8_t audio[] = {0x0e, 14, 4, 0, 0, 0, 0, 0, 1, 255, 2, 255, 0, 0, 0, 0};
        memcpy(d + length, audio, sizeof audio);
        length += sizeof audio;
    } else if (!optical && (page == 3 || page == 4 || page == 8 || page == 0x3f)) {
        if (page == 3 || page == 0x3f) {
            uint8_t *format = d + length;
            format[0] = 3;
            format[1] = 22;
            format[11] = 63;
            format[12] = (uint8_t)(block_size >> 8);
            format[13] = (uint8_t)block_size;
            length += 24;
        }
        if (page == 4 || page == 0x3f) {
            uint8_t *geometry = d + length;
            const uint64_t cylinders = blocks / (16 * 63);
            geometry[0] = 4;
            geometry[1] = 22;
            geometry[2] = (uint8_t)(cylinders >> 16);
            geometry[3] = (uint8_t)(cylinders >> 8);
            geometry[4] = (uint8_t)cylinders;
            geometry[5] = 16;
            geometry[20] = 0x1c;
            geometry[21] = 0x20;
            length += 24;
        }
        if (page == 8 || page == 0x3f) {
            d[length] = 8;
            d[length + 1] = 10;
            length += 12;
        }
    } else if (page != 0) {
        scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x24, 0);
        return;
    }

    const unsigned allocation = long_header ? scsi_xfer_len10(cmd) : cmd[4];
    if (long_header) {
        d[1] = (uint8_t)(length - 2);
        d[3] = !disk || disk->read_only ? 0x80 : 0;
        d[7] = (uint8_t)descriptor;
    } else {
        d[0] = (uint8_t)(length - 1);
        d[2] = !disk || disk->read_only ? 0x80 : 0;
        d[3] = (uint8_t)descriptor;
    }
    c->data_len = allocation < length ? allocation : length;
}

/* MODE SELECT only interprets the first block descriptor, even if the
 * initiator supplies additional descriptors or mode pages. */
static void mode_select_data(scsi_bus *b, const uint8_t *data, unsigned count)
{
    scsi_ctrl *c = &b->ctrl;
    if (c->data_pos < SCSI_MODE_SELECT_PREFIX) {
        unsigned keep = SCSI_MODE_SELECT_PREFIX - c->data_pos;
        if (keep > count) keep = count;
        memcpy(c->data + c->data_pos, data, keep);
    }
    if (count != c->data_len - c->data_pos) return;
    if (c->sel_id < 0 || c->sel_id >= SCSI_MAX_ID) return;
    scsi_target *target = &b->tgt[c->sel_id];
    bebox_disk *disk = target->disk;
    if (!disk || disk->kind != BEBOX_MEDIA_CDROM) return;

    const int long_header = c->cdb[0] == CMD_MODE_SELECT10;
    const unsigned header = long_header ? 8 : 4;
    if (c->data_len < header + 8) return;
    const unsigned descriptor = long_header ? ((unsigned)c->data[6] << 8) | c->data[7] : c->data[3];
    if (descriptor < 8) return;
    const uint8_t *block = c->data + header;
    const uint32_t size = ((uint32_t)block[5] << 16) | ((uint32_t)block[6] << 8) | block[7];
    if (size != 512 && size != 2048) {
        scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x26, 0);
        return;
    }
    disk->block_size = size;
    disk->blocks = bebox_disk_logical_size(disk) / size;
}

static void toc_address(uint8_t *out, uint32_t lba, int msf)
{
    if (msf) {
        const uint64_t frames = (uint64_t)lba + 150u;
        out[1] = (uint8_t)(frames / (60 * 75));
        out[2] = (uint8_t)(frames / 75 % 60);
        out[3] = (uint8_t)(frames % 75);
    } else {
        out[0] = (uint8_t)(lba >> 24);
        out[1] = (uint8_t)(lba >> 16);
        out[2] = (uint8_t)(lba >> 8);
        out[3] = (uint8_t)lba;
    }
}

static void toc_entry(uint8_t *out, unsigned number, unsigned control, uint32_t lba, int msf)
{
    memset(out, 0, 8);
    out[1] = (uint8_t)(0x10 | control);
    out[2] = (uint8_t)number;
    toc_address(out + 4, lba, msf);
}

static void raw_toc_entry(uint8_t *out, unsigned point, unsigned control)
{
    memset(out, 0, 11);
    out[0] = 1; /* Session number. */
    out[1] = (uint8_t)(0x10 | control);
    out[3] = (uint8_t)point;
}

static void read_toc(scsi_bus *b, const scsi_target *target)
{
    if (!target || !target->disk || target->disk->kind != BEBOX_MEDIA_CDROM) {
        scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x20, 0);
        return;
    }
    if (!target->media_present) {
        scsi_sense_error(b, SENSE_NOT_READY, 0x3a, 0);
        return;
    }

    scsi_ctrl *c = &b->ctrl;
    const uint8_t *cmd = c->cdb;
    unsigned format = cmd[2] & 15;
    if (!format) format = cmd[9] >> 6;
    const int msf = (cmd[1] & 2) != 0;
    const bebox_disk *disk = target->disk;
    const unsigned track_count = disk->logical_offset ? 0 : bebox_disk_cd_track_count(disk);
    const bebox_cd_track legacy = {.number = 1, .control = 4, .lba = 0};
    const bebox_cd_track *first = track_count ? bebox_disk_cd_track_at(disk, 0) : &legacy;
    const bebox_cd_track *last = track_count ? bebox_disk_cd_track_at(disk, track_count - 1) : &legacy;
    const uint32_t leadout = track_count ? bebox_disk_cd_leadout(disk) : (uint32_t)disk->blocks;
    unsigned length = 4;
    uint8_t *d = c->data;
    d[2] = d[3] = 1;

    if (format == 0 && (cmd[6] <= last->number || cmd[6] == 0xaa)) {
        d[2] = (uint8_t)first->number;
        d[3] = (uint8_t)last->number;
        for (unsigned i = 0; i < (track_count ? track_count : 1); ++i) {
            const bebox_cd_track *track = track_count ? bebox_disk_cd_track_at(disk, i) : &legacy;
            if (track->number < cmd[6]) continue;
            toc_entry(d + length, track->number, track->control, track->lba, msf);
            length += 8;
        }
        toc_entry(d + length, 0xaa, last->control, leadout, msf);
        length += 8;
    } else if (format == 1) {
        toc_entry(d + length, first->number, first->control, first->lba, msf);
        length += 8;
    } else if (format == 2) {
        raw_toc_entry(d + length, 0xa0, first->control);
        d[length + 8] = (uint8_t)first->number;
        length += 11;
        raw_toc_entry(d + length, 0xa1, last->control);
        d[length + 8] = (uint8_t)last->number;
        length += 11;
        raw_toc_entry(d + length, 0xa2, last->control);
        toc_address(d + length + 7, leadout, 1);
        length += 11;
        for (unsigned i = 0; i < (track_count ? track_count : 1); ++i) {
            const bebox_cd_track *track = track_count ? bebox_disk_cd_track_at(disk, i) : &legacy;
            raw_toc_entry(d + length, track->number, track->control);
            toc_address(d + length + 7, track->lba, 1);
            length += 11;
        }
    } else {
        scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x24, 0);
        return;
    }
    d[0] = (uint8_t)((length - 2) >> 8);
    d[1] = (uint8_t)(length - 2);
    const unsigned allocation = scsi_xfer_len10(cmd);
    c->data_len = allocation < length ? allocation : length;
}

static void scsi_exec(scsi_bus *b, unsigned lun)
{
    const uint8_t *cdb = b->ctrl.cdb;
    const uint8_t op = cdb[0];
    const int id = b->ctrl.sel_id;

    discard_transfer(&b->ctrl);
    b->ctrl.status = SCSI_GOOD;
    if (op != CMD_REQUEST_SENSE) scsi_sense_ok(b);

    scsi_target *t = (id >= 0 && id < SCSI_MAX_ID) ? &b->tgt[id] : NULL;

    if (lun && op != CMD_INQUIRY && op != CMD_REQUEST_SENSE) {
        scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x25, 0);
    } else if (t && t->media_changed && op != CMD_INQUIRY && op != CMD_REQUEST_SENSE) {
        t->media_changed = 0;
        scsi_sense_error(b, SENSE_UNIT_ATTENTION, 0x28, 0);
    } else if (t && t->present && !t->media_present &&
               op != CMD_INQUIRY && op != CMD_REQUEST_SENSE &&
               op != CMD_MODE_SENSE6 && op != CMD_MODE_SENSE10 &&
               op != CMD_MODE_SELECT6 && op != CMD_MODE_SELECT10 &&
               op != CMD_START_STOP && op != CMD_PREVENT_ALLOW) {
        scsi_sense_error(b, SENSE_NOT_READY, 0x3a, 0);
    } else switch (op) {
    case CMD_TEST_UNIT_READY:
        if (!t || !t->present) {
            scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x25, 0x00);
        } else if (!t->media_present) {
            scsi_sense_error(b, SENSE_NOT_READY, 0x3a, 0x00);
        }
        break;

    case CMD_REQUEST_SENSE: {
        scsi_sense_code sense = t ? t->sense : (scsi_sense_code){0};
        if (lun) sense = (scsi_sense_code){SENSE_ILLEGAL_REQUEST, 0x25, 0};
        scsi_format_sense(&b->ctrl, sense);
        const unsigned want = cdb[4] ? cdb[4] : 4u;
        const unsigned n = want < b->ctrl.sense_len ? want : b->ctrl.sense_len;
        memcpy(b->ctrl.data, b->ctrl.sense, n);
        b->ctrl.data_len = n;
        /* Consuming sense data clears CHECK CONDITION. */
        b->ctrl.status = SCSI_GOOD;
        scsi_sense_ok(b);
        break;
    }

    case CMD_INQUIRY: {
        if (cdb[1] & 1) {
            scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x24, 0);
            break;
        }
        uint8_t *d = b->ctrl.data;
        memset(d, 0, 36);
        d[0] = 0x00;                 /* peripheral qualifier + type */
        if (!lun && t && t->present && t->disk) {
            d[0] = (t->disk->kind == BEBOX_MEDIA_CDROM) ? 0x05 : 0x00;
        } else {
            d[0] = 0x7f;             /* No device at this logical unit. */
        }
        d[1] = 0x00;
        if (t && t->disk && t->disk->kind == BEBOX_MEDIA_CDROM) d[1] = 0x80;
        d[2] = 0x02;                 /* version: SPC-2 */
        d[3] = 0x02;                 /* response data format */
        d[4] = 31;                   /* additional length */
        /* vendor (8) / product (16) / revision (4) */
        const char *vendor  = "BEBOX   ";
        const char *product = "EMULATED DISK   ";
        if (t && t->disk && t->disk->kind == BEBOX_MEDIA_CDROM) {
            product = "EMULATED CD-ROM ";
        }
        memcpy(d + 8,  vendor,  8);
        memcpy(d + 16, product, 16);
        memcpy(d + 32, "1.0 ",  4);

        unsigned want = cdb[4];
        if (want > 36) want = 36;
        b->ctrl.data_len = want;
        break;
    }

    case CMD_MODE_SENSE6:
    case CMD_MODE_SENSE10:
        mode_sense(b, t, op == CMD_MODE_SENSE10);
        break;

    case CMD_MODE_SELECT6:
    case CMD_MODE_SELECT10:
        b->ctrl.data_len = op == CMD_MODE_SELECT10 ? scsi_xfer_len10(cdb) : cdb[4];
        b->ctrl.data_out = b->ctrl.data_len != 0;
        break;

    case CMD_READ_CAPACITY: {
        if (!t || !t->present || !t->media_present) {
            scsi_sense_error(b, SENSE_NOT_READY, 0x3a, 0);
            break;
        }
        uint8_t *d = b->ctrl.data;
        memset(d, 0, 8);
        uint32_t last = 0;
        uint32_t bsz  = 512;
        if (t && t->disk) {
            const uint64_t blocks = scsi_disk_blocks(t->disk);
            if (blocks > 0) last = (uint32_t)(blocks - 1);
            bsz = t->disk->block_size ? t->disk->block_size : 512u;
        }
        d[0] = (uint8_t)(last >> 24); d[1] = (uint8_t)(last >> 16);
        d[2] = (uint8_t)(last >> 8);  d[3] = (uint8_t)last;
        d[4] = (uint8_t)(bsz >> 24);  d[5] = (uint8_t)(bsz >> 16);
        d[6] = (uint8_t)(bsz >> 8);   d[7] = (uint8_t)bsz;
        b->ctrl.data_len = 8;
        break;
    }

    case CMD_READ6:
    case CMD_WRITE6:
    case CMD_READ10:
    case CMD_WRITE10:
    case CMD_WRITE_VERIFY10: {
        if (!t || !t->present || !t->disk || !t->media_present) {
            scsi_sense_error(b, SENSE_NOT_READY, 0x3a, 0);
            break;
        }
        const int six_byte = op == CMD_READ6 || op == CMD_WRITE6;
        const int write = op != CMD_READ6 && op != CMD_READ10;
        const uint32_t lba = six_byte ? scsi_lba6(cdb) : scsi_lba10(cdb);
        const uint32_t count = six_byte ? scsi_xfer_len6(cdb) : scsi_xfer_len10(cdb);
        const uint32_t block_size = t->disk->block_size;
        if (!count) break;
        if (!block_size || block_size > sizeof b->ctrl.data ||
            (uint64_t)lba + count > scsi_disk_blocks(t->disk)) {
            scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x21, 0);
            break;
        }
        if (write && (!b->dma_ram || !bebox_disk_writable(t->disk))) {
            scsi_sense_error(b, SENSE_DATA_PROTECT, 0x27, 0);
            break;
        }
        if (!write && scsi_disc_lbas(t->disk) && !bebox_disk_cd_data_range(t->disk, lba, count)) {
            scsi_sense_error(b, SENSE_MEDIUM_ERROR, 0x11, 0);
            break;
        }
        const uint32_t length = count * block_size;
        if (b->dma_ram) {
            b->ctrl.transfer_disk = t->disk;
            b->ctrl.transfer_lba = lba;
            b->ctrl.data_out = write;
            b->ctrl.data_len = length;
            if (write && scsi_stage_disk_write(&b->ctrl) != 0) {
                discard_transfer(&b->ctrl);
                scsi_sense_error(b, SENSE_MEDIUM_ERROR, 0x0c, 0);
            }
        } else if (length <= sizeof b->ctrl.data &&
                   scsi_disk_read(t->disk, lba, b->ctrl.data, length) == length) {
            b->ctrl.data_len = length;
        } else {
            scsi_sense_error(b, SENSE_MEDIUM_ERROR, 0x11, 0);
        }
        break;
    }

    case CMD_START_STOP:
        if (t && t->disk && t->disk->kind == BEBOX_MEDIA_CDROM && (cdb[4] & 3) == 2) {
            t->media_present = 0;
            t->media_changed = 0;
        }
        break;

    case CMD_PREVENT_ALLOW:
    case 0x01: /* REZERO UNIT */
    case 0x04: /* FORMAT UNIT */
    case 0x0b: /* SEEK(6) */
    case 0x16: /* RESERVE(6) */
    case 0x17: /* RELEASE(6) */
    case 0x1d: /* SEND DIAGNOSTIC */
    case 0x2b: /* SEEK(10) */
    case 0x2f: /* VERIFY(10) */
        /* Acknowledge these commands without a data phase. */
        break;

    case 0x35: /* SYNCHRONIZE CACHE(10) */
        if (!t || !t->present)
            scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x25, 0);
        else if (bebox_disk_sync(t->disk) != 0)
            scsi_sense_error(b, SENSE_MEDIUM_ERROR, 0x0c, 0);
        break;

    case CMD_READ_TOC:
        read_toc(b, t);
        break;

    default:
        /* Unsupported commands report ILLEGAL REQUEST with CHECK CONDITION. */
        scsi_sense_error(b, SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
        if (b->ctrl.log_count < SCSI_LOG_MAX) {
            b->ctrl.log_count++;
            fprintf(stderr, "scsi: ID %d unsupported command %02x\n", id, op);
        }
        break;
    }

    /* The simple I/O path signals completion directly. SCRIPTS handles its
     * own interrupts. */
    if (!b->dma_ram) b->ctrl.irq_pending = 1;

    /* The log always prints ten CDB bytes, padding shorter commands with
     * zeroes. The suffix reports the transfer direction. */
    if (b->verbose || b->ctrl.log_count < SCSI_LOG_MAX) {
        if (!b->verbose) b->ctrl.log_count++;
        uint8_t c[10];
        for (unsigned i = 0; i < 10; i++)
            c[i] = (i < b->ctrl.cdb_len) ? b->ctrl.cdb[i] : 0u;
        fprintf(stderr,
                "scsi: ID %d cdb %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x:"
                " status %02x sense %x/%02x, %u bytes %s\n",
                id, c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], c[9],
                b->ctrl.status,
                b->ctrl.status == SCSI_CHECK_COND ? b->ctrl.sense[2] & 15u : 0u,
                b->ctrl.status == SCSI_CHECK_COND ? b->ctrl.sense[12] : 0u,
                b->ctrl.data_len,
                b->ctrl.data_out ? "out" : (b->ctrl.data_len ? "in" : ""));
    }
}

/* NCR53C810 SCRIPTS operate on little-endian words in PCI DMA RAM. */
enum {
    NCR_DSTAT = 0x0c, NCR_ISTAT = 0x14, NCR_DSA = 0x10,
    NCR_DBC = 0x24, NCR_DNAD = 0x28, NCR_DSP = 0x2c, NCR_DSPS = 0x30,
    NCR_DIEN = 0x39, NCR_DCNTL = 0x3b, NCR_SIEN0 = 0x40,
    NCR_SIEN1 = 0x41, NCR_SIST0 = 0x42, NCR_SIST1 = 0x43,
    NCR_ILLEGAL = 1, NCR_SIR = 4, NCR_ABORT = 0x10, NCR_BUS_FAULT = 0x20,
    NCR_UNEXPECTED_DISCONNECT = 4, NCR_PHASE_MISMATCH = 0x80, NCR_SELECTION_TIMEOUT = 4,
    NCR_SIGP = 0x20,
    NCR_MESSAGE_OUT_LIMIT = 16,
};

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_le32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(value >> (8 * i));
}

static uint8_t *dma_pointer(scsi_bus *b, uint32_t address, uint32_t size)
{
    /* The MPC105 exposes system RAM to PCI bus masters at 0x80000000. */
    address -= 0x80000000u;
    if (!b->dma_ram || (uint64_t)address + size > b->dma_size) return NULL;
    return b->dma_ram + address;
}

static uint32_t relative24(uint32_t value)
{
    return (value & 0x800000u) ? value | 0xff000000u : value & 0xffffffu;
}

static void ncr_update_irq(scsi_ctrl *c)
{
    c->irq_pending = !(c->reg[NCR_DCNTL] & 2) &&
        ((c->dstat & c->reg[NCR_DIEN]) || (c->sist0 & c->reg[NCR_SIEN0]) ||
         (c->sist1 & c->reg[NCR_SIEN1]) || c->intfly);
}

static void ncr_stop(scsi_ctrl *c, uint8_t status)
{
    c->dstat |= status;
    c->running = 0;
    ncr_update_irq(c);
}

unsigned scsi_command_length(uint8_t opcode)
{
    /* Assign six bytes to the remaining groups, including vendor CDBs. */
    static const uint8_t lengths[8] = {6, 10, 10, 6, 6, 12, 6, 6};
    return lengths[opcode >> 5];
}

static uint32_t ncr_disk_transfer(scsi_bus *b, uint8_t *dma, uint32_t count)
{
    scsi_ctrl *c = &b->ctrl;
    bebox_disk *disk = c->transfer_disk;
    if (c->write_buffer) {
        memcpy(c->write_buffer + c->data_pos, dma, count);
        if (c->data_pos + count == c->data_len) {
            if (bebox_disk_write(disk, c->transfer_lba, c->write_buffer, c->data_len) != c->data_len)
                scsi_sense_error(b, SENSE_MEDIUM_ERROR, 0x0c, 0);
            release_write_buffer(c);
        }
        return count;
    }

    /* Reads stream by sector. A legacy native checkpoint can also resume a
     * write with some sectors already committed and one partially staged. */
    const uint32_t block_size = disk->block_size;
    uint32_t done = 0;
    while (done < count) {
        const uint32_t pos = c->data_pos + done;
        const uint64_t block = (uint64_t)c->transfer_lba + pos / block_size;
        const uint32_t offset = pos % block_size;
        uint32_t chunk = block_size - offset;
        if (chunk > count - done) chunk = count - done;
        if (c->data_out) {
            memcpy(c->data + offset, dma + done, chunk);
            if (offset + chunk == block_size &&
                bebox_disk_write(disk, block, c->data, block_size) != block_size) {
                scsi_sense_error(b, SENSE_MEDIUM_ERROR, 0x0c, 0);
                break;
            }
        } else {
            if (offset == 0 && scsi_disk_read(disk, block, c->data, block_size) != block_size) {
                scsi_sense_error(b, SENSE_MEDIUM_ERROR, 0x11, 0);
                break;
            }
            memcpy(dma + done, c->data + offset, chunk);
        }
        done += chunk;
    }
    return done;
}

static uint32_t ncr_message_out(scsi_ctrl *c, const uint8_t *message, uint32_t count)
{
    /* Complete the message exchange at the end of this MOVE.
     * It accepts at most 16 bytes before reporting a DMA residual. */
    c->atn = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t code = message[i];
        if (code & 0x80) {
            c->lun = code & 7;
        } else if (code == 0x06 || code == 0x0c || code == 0x0d) {
            ncr_disconnect(c);
            return count;
        } else if (code == 0x01) {
            c->message_reject_pending = 1;
            break;
        } else if (code >= 0x20 && code <= 0x2f) {
            ++i; /* The following byte is the queue tag or residue. */
        } else if (code != SCSI_MESSAGE_REJECT && code != 0x08) {
            c->message_reject_pending = 1;
        }
    }
    c->phase = c->message_reject_pending ? 7 : 2;
    return count;
}

static int ncr_move(scsi_bus *b, uint32_t instruction, uint32_t address)
{
    scsi_ctrl *c = &b->ctrl;
    uint32_t count = instruction & 0xffffffu;
    const unsigned phase = (instruction >> 24) & 7;
    if (instruction & 0x10000000u) {
        const uint32_t descriptor = read_le32(c->reg + NCR_DSA) + relative24(address);
        const uint8_t *table = dma_pointer(b, descriptor, 8);
        if (!table) return -1;
        count = read_le32(table) & 0xffffffu;
        address = read_le32(table + 4);
    } else if (instruction & 0x20000000u) {
        const uint8_t *pointer = dma_pointer(b, address, 4);
        if (!pointer) return -1;
        address = read_le32(pointer);
    }
    if (!count) return -1;
    if (c->sel_id < 0) {
        c->sist0 |= NCR_UNEXPECTED_DISCONNECT;
        ncr_stop(c, 0);
        return 0;
    }
    uint32_t transferred = 0;
    if (c->phase == (int)phase && !c->disconnect_pending) {
        const uint32_t span = phase == 6 && count > NCR_MESSAGE_OUT_LIMIT ? NCR_MESSAGE_OUT_LIMIT : count;
        uint8_t *data = dma_pointer(b, address, span);
        if (!data) return -1;
        switch (phase) {
        case 6: /* MESSAGE OUT */
            transferred = ncr_message_out(c, data, span);
            break;
        case 2: { /* COMMAND */
            if (!c->cdb_got) {
                c->cdb_len = scsi_command_length(data[0]);
                memset(c->cdb, 0, sizeof c->cdb);
            }
            if (!c->cdb_len || c->cdb_got >= c->cdb_len) break;
            const unsigned remaining = c->cdb_len - c->cdb_got;
            transferred = count < remaining ? count : remaining;
            memcpy(c->cdb + c->cdb_got, data, transferred);
            c->cdb_got += transferred;
            if (c->cdb_got == c->cdb_len) {
                /* The command remains latched until the next selection. */
                /* On the NCR bus, SELECT defaults to LUN 0 and only IDENTIFY changes it. */
                scsi_exec(b, (unsigned)c->lun);
                c->phase = c->data_len ? !c->data_out : 3;
            }
            break;
        }
        case 0: /* DATA OUT */
        case 1: /* DATA IN */
            transferred = c->data_len - c->data_pos;
            if (transferred > count) transferred = count;
            if (c->transfer_disk) transferred = ncr_disk_transfer(b, data, transferred);
            else if (c->data_out) mode_select_data(b, data, transferred);
            else memcpy(data, c->data + c->data_pos, transferred);
            c->data_pos += transferred;
            if (c->data_pos == c->data_len || c->status != SCSI_GOOD) c->phase = 3;
            break;
        case 3: /* STATUS */
            data[0] = c->status;
            transferred = 1;
            c->phase = 7;
            break;
        case 7: /* MESSAGE IN */
            transferred = 1;
            if (c->message_reject_pending) {
                data[0] = SCSI_MESSAGE_REJECT;
                c->message_reject_pending = 0;
                c->phase = 2;
            } else {
                data[0] = 0; /* COMMAND COMPLETE */
                discard_transfer(c);
                c->disconnect_pending = 1;
            }
            break;
        }
        if (transferred && (phase & 1)) c->reg[8] = data[0];
    }
    write_le32(c->reg + NCR_DBC, (instruction & 0xff000000u) | (count - transferred));
    write_le32(c->reg + NCR_DNAD, address + transferred);
    if (count != transferred) {
        c->sist0 |= NCR_PHASE_MISMATCH;
        ncr_stop(c, 0);
    }
    return 0;
}

static uint8_t ncr_read(scsi_ctrl *c, unsigned reg);
static void ncr_write(scsi_bus *b, unsigned reg, uint8_t value);

static void ncr_register_alu(scsi_bus *b, unsigned command, uint32_t op)
{
    scsi_ctrl *c = &b->ctrl;
    const unsigned reg = (op >> 16) & 0x7f;
    const unsigned operation = (op >> 24) & 7;
    const uint8_t immediate = (uint8_t)(op >> 8);
    const unsigned carry_in = c->carry != 0;
    unsigned value = immediate;
    if (command == 5) value = c->reg[8];
    /* MOVE immediate skips the register read and its side effects. */
    else if (command == 6 || operation != 0) value = ncr_read(c, reg);

    switch (operation) {
    case 1:
        c->carry = value >> 7;
        value = (value << 1) | carry_in;
        break;
    case 2: value |= immediate; break;
    case 3: value ^= immediate; break;
    case 4: value &= immediate; break;
    case 5:
        c->carry = value & 1;
        value = (value >> 1) | (carry_in << 7);
        break;
    case 6:
    case 7:
        value += immediate + (operation == 7 ? carry_in : 0);
        c->carry = value >> 8;
        break;
    }

    if (command == 6) c->reg[8] = (uint8_t)value;
    else ncr_write(b, reg, (uint8_t)value);
}

static void ncr_run(scsi_bus *b)
{
    scsi_ctrl *c = &b->ctrl;
    if (c->executing) return;
    c->executing = 1;
    for (unsigned budget = 0; c->running && budget < 4096; budget++) {
        const uint32_t pc = read_le32(c->reg + NCR_DSP);
        const uint8_t *script = dma_pointer(b, pc, 8);
        if (!script) { ncr_stop(c, NCR_BUS_FAULT); break; }
        const uint32_t op = read_le32(script), arg = read_le32(script + 4);
        const uint32_t next = pc + 8;
        write_le32(c->reg + NCR_DSP, next);
        write_le32(c->reg + NCR_DBC, op);
        write_le32(c->reg + NCR_DSPS, arg);
        switch (op >> 30) {
        case 0:
            if (ncr_move(b, op, arg) != 0) ncr_stop(c, NCR_BUS_FAULT);
            break;
        case 1: {
            const unsigned command = (op >> 27) & 7;
            if (command == 0) {
                uint32_t select = op;
                if (op & 0x02000000u) {
                    const uint8_t *entry = dma_pointer(b, read_le32(c->reg + NCR_DSA) + relative24(op), 4);
                    if (!entry) { ncr_stop(c, NCR_BUS_FAULT); break; }
                    select = read_le32(entry);
                    c->reg[3] = (uint8_t)(select >> 24);
                    c->reg[5] = (uint8_t)(select >> 8);
                }
                const unsigned target = (select >> 16) & 15;
                c->reg[6] = (uint8_t)target;
                if (c->sel_id >= 0) break;
                if (target >= SCSI_MAX_ID || !b->tgt[target].present) {
                    c->sist1 |= NCR_SELECTION_TIMEOUT;
                    ncr_stop(c, 0);
                } else {
                    discard_transfer(c);
                    c->cdb_got = 0;
                    c->sel_id = (int)target;
                    c->atn = (op & 0x01000000u) != 0;
                    c->phase = c->atn ? 6 : 2;
                    c->lun = 0;
                }
            } else if (command == 1) {
                ncr_disconnect(c);
            } else if (command == 2) {
                c->resume_dsp = (op & 0x04000000u) ? next + relative24(arg) : arg;
                if (c->reg[NCR_ISTAT] & NCR_SIGP) {
                    write_le32(c->reg + NCR_DSP, c->resume_dsp);
                } else {
                    c->running = 0;
                    c->wait_reselect = 1;
                }
            } else if (command == 3 || command == 4) {
                if (op & 0x400) c->carry = command == 3;
                if (op & 8) {
                    c->atn = command == 3;
                    if (c->atn && c->sel_id >= 0 && !c->disconnect_pending && c->phase != 6) {
                        c->phase = 6;
                        c->message_reject_pending = 0;
                    }
                }
                if (command == 4 && (op & 0x40) && c->disconnect_pending) {
                    ncr_disconnect(c);
                }
            } else {
                ncr_register_alu(b, command, op);
            }
            break;
        }
        case 2: {
            int condition = 1;
            if (op & 0x00020000u)
                condition = !c->disconnect_pending && c->phase == (int)((op >> 24) & 7);
            if (op & 0x00040000u) {
                const uint8_t mask = (uint8_t)~(op >> 8);
                condition = condition && ((c->reg[8] & mask) == ((uint8_t)op & mask));
            }
            if (op & 0x00200000u) condition = condition && c->carry;
            if (condition != ((op & 0x00080000u) != 0)) break;
            const uint32_t target = (op & 0x00800000u) ? next + relative24(arg) : arg;
            switch ((op >> 27) & 7) {
            case 0: write_le32(c->reg + NCR_DSP, target); break;
            case 1:
                write_le32(c->reg + 0x1c, next);
                write_le32(c->reg + NCR_DSP, target);
                break;
            case 2: write_le32(c->reg + NCR_DSP, read_le32(c->reg + 0x1c)); break;
            case 3:
                if (op & 0x00100000u) { c->intfly = 1; ncr_update_irq(c); }
                else ncr_stop(c, NCR_SIR);
                break;
            default: ncr_stop(c, NCR_ILLEGAL); break;
            }
            break;
        }
        case 3: {
            const uint8_t *destination = dma_pointer(b, next, 4);
            const uint32_t count = op & 0xffffffu;
            if (op & 0x20000000u) { ncr_stop(c, NCR_ILLEGAL); break; }
            if (!destination) { ncr_stop(c, NCR_BUS_FAULT); break; }
            const uint32_t dst = read_le32(destination);
            const int source_io = (c->reg[0x38] & 0x20) != 0;
            const int target_io = (c->reg[0x38] & 0x10) != 0;
            const uint8_t *source = source_io ? NULL : dma_pointer(b, arg, count);
            uint8_t *target = target_io ? NULL : dma_pointer(b, dst, count);
            if ((source_io ? !b->dma_io_read || (uint64_t)arg + count > UINT64_C(0x100000000) : !source) ||
                (target_io ? !b->dma_io_write || (uint64_t)dst + count > UINT64_C(0x100000000) : !target)) {
                ncr_stop(c, NCR_BUS_FAULT);
                break;
            }
            if (!source_io && !target_io) {
                memmove(target, source, count);
            } else {
                for (uint32_t i = 0; i < count; i++) {
                    const uint8_t byte = source_io
                        ? b->dma_io_read(b->dma_io_user, arg + i) : source[i];
                    if (target_io) b->dma_io_write(b->dma_io_user, dst + i, byte);
                    else target[i] = byte;
                }
            }
            write_le32(c->reg + NCR_DSP, next + 4);
            break;
        }
        }
    }
    c->executing = 0;
}

static void ncr_start(scsi_bus *b)
{
    b->ctrl.running = 1;
    b->ctrl.wait_reselect = 0;
    ncr_run(b);
}

void scsi_run(scsi_bus *b)
{
    if (b->ctrl.running) ncr_run(b);
}

static uint8_t ncr_read(scsi_ctrl *c, unsigned reg)
{
    uint8_t value;
    switch (reg) {
    case NCR_DSTAT: value = c->dstat | 0x80; c->dstat = 0; break;
    case NCR_SIST0: value = c->sist0; c->sist0 = 0; break;
    case NCR_SIST1: value = c->sist1; c->sist1 = 0; break;
    case NCR_ISTAT:
        return (c->reg[reg] & 0xf0) | (c->dstat ? 1 : 0) |
               ((c->sist0 || c->sist1) ? 2 : 0) | (c->intfly ? 4 : 0) |
               (c->sel_id >= 0 ? 8 : 0);
    case 0x0b: return c->phase < 0 ? 0 : 0xa0 | (c->atn ? 8 : 0) | (uint8_t)c->phase;
    case 0x0e: return c->phase < 0 ? 0 : (uint8_t)c->phase;
    case 0x1a: c->reg[NCR_ISTAT] &= (uint8_t)~NCR_SIGP; return c->reg[reg];
    default: return c->reg[reg];
    }
    ncr_update_irq(c);
    return value;
}

static void ncr_write(scsi_bus *b, unsigned reg, uint8_t value)
{
    scsi_ctrl *c = &b->ctrl;
    switch (reg) {
    case NCR_DSTAT: case NCR_SIST0: case NCR_SIST1: case 0x0e:
        return;
    case NCR_ISTAT:
        /* A write can latch SIGP. A CTEST2 read or controller reset clears it. */
        c->reg[reg] = (value & 0x30) | (c->reg[reg] & NCR_SIGP);
        if (value & 0x40) {
            ncr_disconnect(c);
            memset(c->reg, 0, sizeof c->reg);
            c->reg[reg] = 0x40;
            c->reg[0x1b] = 0x10;
            c->dstat = c->sist0 = c->sist1 = 0;
            c->running = c->wait_reselect = c->intfly = c->carry = 0;
        } else if (value & 0x80) {
            c->wait_reselect = 0;
            ncr_stop(c, NCR_ABORT);
        } else if ((value & NCR_SIGP) && c->wait_reselect) {
            write_le32(c->reg + NCR_DSP, c->resume_dsp);
            ncr_start(b);
        }
        if (value & 4) c->intfly = 0;
        break;
    case 1:
        if ((value & 8) && !(c->reg[reg] & 8)) {
            ncr_disconnect(c);
            c->sist0 |= 2;
            c->running = c->wait_reselect = 0;
        }
        c->reg[reg] = value;
        break;
    case 0x1b: c->reg[reg] = (c->reg[reg] & 0xf0) | (value & 0x0b); break;
    case NCR_DSP + 3:
        c->reg[reg] = value;
        if (!(c->reg[0x38] & 1)) ncr_start(b);
        break;
    case NCR_DCNTL:
        c->reg[reg] = value & (uint8_t)~4u;
        if ((value & 4) && !c->running) ncr_start(b);
        break;
    default: c->reg[reg] = value; break;
    }
    ncr_update_irq(c);
}

int scsi_io_write(scsi_bus *b, uint16_t port, uint8_t val)
{
    const uint32_t wb = scsi_win_base(b);
    if (port < wb || port >= wb + SCSI_WINDOW_SIZE) return 0;
    const unsigned off = (unsigned)(port - wb);
    if (off >= SCSI_REG_COUNT) return 0;

    if (b->dma_ram) { ncr_write(b, off, val); return 1; }
    b->ctrl.reg[off] = val;

    /* The simple I/O path latches the target from SDID and accumulates CDB
     * bytes in FIFO until the command register is written. */
    switch (off) {
    case 0x02:                     /* SDID: SCSI destination ID */
        b->ctrl.sel_id = (int)(val & 0x0fu);
        break;
    case 0x06:
        if (b->ctrl.data_out && !b->ctrl.transfer_disk && b->ctrl.data_pos < b->ctrl.data_len) {
            mode_select_data(b, &val, 1);
            b->ctrl.data_pos++;
        } else if (b->ctrl.cdb_got < sizeof(b->ctrl.cdb))
            b->ctrl.cdb[b->ctrl.cdb_got++] = val;
        break;
    case 0x0b:
        b->ctrl.cdb_len = b->ctrl.cdb_got;
        b->ctrl.cdb_got = 0;
        scsi_exec(b, b->ctrl.cdb[1] >> 5);
        break;
    default:
        break;
    }
    return 1;
}

int scsi_io_read(scsi_bus *b, uint16_t port, uint8_t *out)
{
    const uint32_t wb = scsi_win_base(b);
    if (port < wb || port >= wb + SCSI_WINDOW_SIZE) return 0;
    const unsigned off = (unsigned)(port - wb);
    if (off >= SCSI_REG_COUNT) return 0;

    if (b->dma_ram) { *out = ncr_read(&b->ctrl, off); return 1; }

    switch (off) {
    case 0x06:
        if (!b->ctrl.data_out && b->ctrl.data_pos < b->ctrl.data_len) {
            *out = b->ctrl.data[b->ctrl.data_pos++];
        } else {
            *out = b->ctrl.status;
        }
        break;
    case 0x07:                     /* ISTAT */
        *out = (uint8_t)(SCSI_ISTAT_CON |
                         (b->ctrl.irq_pending ? SCSI_ISTAT_DIP : 0u));
        break;
    default:
        *out = b->ctrl.reg[off];
        break;
    }
    return 1;
}

uint8_t scsi_reg_read(scsi_bus *b, unsigned reg)
{
    return reg < SCSI_REG_COUNT ? ncr_read(&b->ctrl, reg) : 0xff;
}

void scsi_reg_write(scsi_bus *b, unsigned reg, uint8_t value)
{
    if (reg < SCSI_REG_COUNT) ncr_write(b, reg, value);
}
