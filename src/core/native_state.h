#ifndef BEBOX_NATIVE_STATE_H
#define BEBOX_NATIVE_STATE_H

#include "core/machine.h"
#include <stdio.h>

enum { NATIVE_CD_CONFIGURED, NATIVE_CD_REPLACED, NATIVE_CD_EJECTED };
typedef struct {
    uint8_t mode;
    uint16_t block_size;
    char path[1024];
} native_cd_info;

typedef struct {
    unsigned ram_mb, clock_hz, tmu_count;
    int bbvideo, net, s3;
    native_cd_info cd[SCSI_MAX_ID];
    char floppy[1024];
} native_state_info;

/* Read the machine configuration, leaving the file at the device payload. */
int native_state_probe(FILE *file, native_state_info *info);
/* Use the live optical state from the checkpoint, or the configured medium. */
int native_state_attach_scsi(machine *m, int id, const char *configured,
                             const native_state_info *info);
/* Load into a newly initialized machine with its configured media attached.
 * The caller discards the machine on failure. */
int native_state_load(FILE *file, machine *m, const native_state_info *info);
/* Call after the emulation loop and host audio callback have stopped. */
int native_state_save(const char *path, machine *m);

#endif
