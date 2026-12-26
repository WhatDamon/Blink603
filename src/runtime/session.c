#include "runtime/session.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char nvram_path[] = "bebox_nvram.bin";

void bebox_load_nvram(rtc_dev *rtc)
{
    FILE *file = fopen(nvram_path, "rb");
    if (!file) {
        if (errno != ENOENT) fprintf(stderr, "rtc: cannot read %s\n", nvram_path);
        return;
    }
    uint8_t contents[RTC_NVRAM_SIZE];
    const int valid = fread(contents, 1, sizeof contents, file) == sizeof contents &&
                      fgetc(file) == EOF && !ferror(file);
    const int closed = fclose(file) == 0;
    if (valid && closed)
        memcpy(rtc->reg + RTC_NVRAM_OFFSET, contents, sizeof contents);
    else
        fprintf(stderr, "rtc: invalid NVRAM file %s\n", nvram_path);
}

static int bebox_save_nvram(const rtc_dev *rtc)
{
    char temporary[] = "bebox_nvram.bin.XXXXXX";
    const int fd = mkstemp(temporary);
    if (fd >= 0) {
        FILE *file = fdopen(fd, "wb");
        if (file) {
            const int written = fwrite(rtc->reg + RTC_NVRAM_OFFSET, 1, RTC_NVRAM_SIZE, file) == RTC_NVRAM_SIZE &&
                                fflush(file) == 0 && fsync(fd) == 0;
            const int closed = fclose(file) == 0;
            if (written && closed && rename(temporary, nvram_path) == 0)
                return 0;
        } else {
            close(fd);
        }
        unlink(temporary);
    }
    fprintf(stderr, "rtc: cannot save %s\n", nvram_path);
    return -1;
}

static void bebox_preserve_share(const share_vol *share)
{
    char path[] = "bebox-share-recovery-XXXXXX.img";
    const int fd = mkstemps(path, 4);
    if (fd >= 0) {
        FILE *file = fdopen(fd, "wb");
        if (file) {
            const int complete = fwrite(share->img, 1, share->img_size, file) == share->img_size &&
                                 fflush(file) == 0 && fsync(fd) == 0;
            const int closed = fclose(file) == 0;
            if (complete && closed) {
                fprintf(stderr, "share: unsynced guest disk saved in %s\n", path);
                return;
            }
        } else {
            close(fd);
        }
        unlink(path);
    }
    fprintf(stderr, "share: could not save the unsynced guest disk\n");
}

static int bebox_sync_machine_disks(const machine *m)
{
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i)
        if (bebox_disk_sync(&m->scsi_media[i]) != 0) return -1;
    for (unsigned i = 0; i < 2; ++i)
        if (bebox_disk_sync(&m->ide_media[i]) != 0) return -1;
    return bebox_disk_sync(&m->floppy_media);
}

void bebox_retain_restart_media(bebox_restart_media *media, machine *m,
                                int keep_fixed_disks, int keep_floppy)
{
    if (keep_fixed_disks) {
        machine_detach_scsi_media(m, &media->scsi);
        media->has_scsi = 1;
        for (unsigned i = 0; i < 2; ++i) {
            if (!m->ide_media[i].fh) continue;
            media->ide[i] = m->ide_media[i];
            m->ide_media[i] = (bebox_disk){0};
        }
    }
    if (keep_floppy) {
        media->floppy = m->floppy_media;
        m->floppy_media = (bebox_disk){0};
        media->has_floppy = 1;
    }
    if (m->bus.rom_present) {
        media->rom = m->bus.rom;
        m->bus.rom = NULL;
    }
}

void bebox_release_restart_media(bebox_restart_media *media)
{
    machine_close_scsi_media(&media->scsi);
    bebox_disk_close(&media->floppy);
    for (unsigned i = 0; i < 2; ++i) bebox_disk_close(&media->ide[i]);
    free(media->rom);
    *media = (bebox_restart_media){0};
}

void bebox_restore_restart_media(bebox_restart_media *media, machine *m, int hardware_trial)
{
    if (media->rom) {
        bebus_set_rom(&m->bus, media->rom, BEBUS_ROM_SIZE);
        if (!hardware_trial) {
            free(media->rom);
            media->rom = NULL;
        }
    }
    if (media->has_scsi && !hardware_trial) {
        machine_reattach_scsi_media(m, &media->scsi);
        media->has_scsi = 0;
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (hardware_trial || !media->ide[i].fh) continue;
        m->ide_media[i] = media->ide[i];
        media->ide[i] = (bebox_disk){0};
        ide_attach(&m->ide[i], &m->ide_media[i]);
    }
    m->ide_selected = !m->ide[0].present && m->ide[1].present;
}

const char *bebox_prepare_restart(const machine *m, share_vol *share)
{
    if (bebox_sync_machine_disks(m) != 0)
        return "Could not sync the disk images. The guest is still running.";
    if (m->ide_media[1].memory_changed && share_writeback(share, stdout) != 0)
        return "Could not save the shared folder. The guest is still running.";
    if (bebox_save_nvram(&m->rtc) != 0)
        return "Could not save NVRAM. The guest is still running.";
    return NULL;
}

int bebox_finish_session(const machine *m, share_vol *share, int suspended)
{
    int exit_status = 0;
    if (!suspended && m->ide_media[1].memory_changed && share_writeback(share, stdout) != 0) {
        fprintf(stderr, "share: could not merge all guest changes\n");
        bebox_preserve_share(share);
        exit_status = 1;
    }
    if (bebox_save_nvram(&m->rtc) != 0) exit_status = 1;
    return exit_status;
}
