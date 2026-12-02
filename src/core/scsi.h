/* NCR53C810 controller and emulated SCSI targets. */
#ifndef BEBOX_SCSI_H
#define BEBOX_SCSI_H

#include <stdint.h>

#include "disk/disk.h"

#define SCSI_MAX_ID     7
#define SCSI_IO_BASE     0xf000u
#define SCSI_REG_COUNT   0x80
#define SCSI_WINDOW_SIZE 0x80u
#define SCSI_MESSAGE_REJECT 0x07u
#define SCSI_MODE_SELECT_PREFIX 16u

#define SCSI_ISTAT_DIP  0x10u   /* DMA interrupt pending. */
#define SCSI_ISTAT_SIP  0x04u   /* SCSI interrupt pending. */
#define SCSI_ISTAT_CON  0x80u

typedef struct {
    uint8_t reg[SCSI_REG_COUNT];

    /* An unprogrammed BAR selects SCSI_IO_BASE. */
    uint32_t io_base;
    uint32_t mem_base;
    int      io_enabled;   /* PCI COMMAND I/O-space enable. */

    int phase, lun;
    int running, executing, wait_reselect, intfly, carry;
    uint8_t atn, message_reject_pending;
    uint8_t disconnect_pending; /* COMMAND COMPLETE sent, awaiting disconnect. */
    uint32_t resume_dsp;
    uint8_t dstat, sist0, sist1;

    int     sel_id;

    uint8_t cdb[16];
    unsigned cdb_len;
    unsigned cdb_got;

    uint8_t  data[4096];
    unsigned data_len;
    unsigned data_pos;
    bebox_disk *transfer_disk;
    uint32_t transfer_lba;
    uint8_t *write_buffer; /* Command data awaiting the end of DATA OUT. */
    int data_out;

    uint8_t  status;
    uint8_t  sense[18];
    unsigned sense_len;

    int      irq_pending;

    unsigned log_count;
} scsi_ctrl;

typedef struct {
    uint8_t key, asc, ascq;
} scsi_sense_code;

typedef struct {
    bebox_disk *disk;       /* NULL for an empty target. */
    int         present;
    int         media_present;
    int         media_changed;
    scsi_sense_code sense;
    char        replacement_cd[1024];  /* CUE/ISO path selected while running. */
} scsi_target;

typedef struct {
    scsi_ctrl   ctrl;
    scsi_target tgt[SCSI_MAX_ID];
    int verbose;
    uint8_t *dma_ram;
    uint32_t dma_size;
    void *dma_io_user;
    uint8_t (*dma_io_read)(void *user, uint32_t port);
    void (*dma_io_write)(void *user, uint32_t port, uint8_t value);
} scsi_bus;

void scsi_reset(scsi_bus *b);
void scsi_free(scsi_bus *b);
unsigned scsi_command_length(uint8_t opcode);
int scsi_disk_write_valid(const scsi_ctrl *c, const bebox_disk *disk);
/* Allocate staging for a validated disk write, including checkpoint restore. */
int scsi_stage_disk_write(scsi_ctrl *c);
void scsi_set_dma_ram(scsi_bus *b, uint8_t *ram, uint32_t size);
void scsi_run(scsi_bus *b);
uint8_t scsi_reg_read(scsi_bus *b, unsigned reg);
void scsi_reg_write(scsi_bus *b, unsigned reg, uint8_t value);

/* Attach caller-owned media at the given target ID. */
void scsi_attach(scsi_bus *b, int id, bebox_disk *disk);
/* Replace or eject an existing optical target while it has no active command.
 * The caller owns both media objects, including the ejected disc. */
int scsi_change_cd(scsi_bus *b, int id, bebox_disk *disk);

/* Register accesses return 1 when claimed. */
int  scsi_io_write(scsi_bus *b, uint16_t port, uint8_t val);
int  scsi_io_read(scsi_bus *b, uint16_t port, uint8_t *out);

int  scsi_claims(uint16_t port);
int  scsi_claims_bus(const scsi_bus *b, uint16_t port);
uint32_t scsi_win_base(const scsi_bus *b);
/* Synchronize I/O decoding from the raw PCI BAR0 and COMMAND values. */
void scsi_set_io_bar(scsi_bus *b, uint32_t bar0, uint16_t cmd);

#endif /* BEBOX_SCSI_H */
