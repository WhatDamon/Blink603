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

enum {
    NATIVE_LOAD_INVALID = -1,
    NATIVE_LOAD_UNSUPPORTED = -2,
    NATIVE_LOAD_MEDIA_MISMATCH = -3
};

/* Read the machine configuration, leaving the file at the device payload. */
int native_state_probe(FILE *file, native_state_info *info);
int native_state_probe_result(FILE *file, native_state_info *info);
/* Use the live optical state from the checkpoint, or the configured medium. */
int native_state_attach_scsi(machine *m, int id, const char *configured,
                             const native_state_info *info);
/* Load into a newly initialized machine with its configured media attached.
 * The caller discards the machine on failure. */
int native_state_load(FILE *file, machine *m, const native_state_info *info);
int native_state_load_result(FILE *file, machine *m, const native_state_info *info);
enum {
    NATIVE_SAVE_FAILED = -1,
    NATIVE_SAVE_OK = 0,
    NATIVE_SAVE_DIRECTORY_UNSYNCED = 1
};

/* Call with the emulation loop and audio callback paused. A directory sync
 * failure means the new checkpoint is visible, but its durability is uncertain. */
int native_state_save(const char *path, machine *m);

#endif
