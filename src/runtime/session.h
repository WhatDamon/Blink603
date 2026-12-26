#ifndef BEBOX_RUNTIME_SESSION_H
#define BEBOX_RUNTIME_SESSION_H

#include "core/native_state.h"
#include "core/share.h"

/* Own the media and ROM between machine instances, including a settings trial. */
typedef struct {
    uint8_t *rom;
    machine_scsi_media scsi;
    bebox_disk floppy, ide[2];
    int has_scsi, has_floppy;
} bebox_restart_media;

void bebox_load_nvram(rtc_dev *rtc);
const char *bebox_prepare_restart(const machine *m, share_vol *share);
void bebox_retain_restart_media(bebox_restart_media *media, machine *m, int keep_fixed_disks, int keep_floppy);
void bebox_restore_restart_media(bebox_restart_media *media, machine *m, int hardware_trial);
void bebox_release_restart_media(bebox_restart_media *media);
int bebox_finish_session(const machine *m, share_vol *share, int suspended);

FILE *bebox_open_resume(const char *path, int explicit_resume, native_state_info *info,
                        char *error, size_t size, int *failure);
int bebox_consume_snapshot(FILE *file);
/* The CLI passes NULL for both UI arguments. A published save ends the session. */
int bebox_suspend(machine *m, int enabled, int (*interrupted)(void), int *paused);

#endif
