#ifndef BEBOX_MACHINE_SETUP_H
#define BEBOX_MACHINE_SETUP_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    BEBOX_DISPLAY_CIRRUS, BEBOX_DISPLAY_BBVIDEO, BEBOX_DISPLAY_S3, BEBOX_DISPLAY_COUNT
} bebox_display_adapter;

enum { BEBOX_VOODOO_MODE_COUNT = 3 };
typedef enum {
    BEBOX_SETUP_SOURCE_AUTO, BEBOX_SETUP_SOURCE_CD, BEBOX_SETUP_SOURCE_DISK, BEBOX_SETUP_SOURCE_FLOPPIES
} bebox_setup_source;
typedef enum { BEBOX_BOOT_DEFAULT, BEBOX_BOOT_DIRECT, BEBOX_BOOT_ROM } bebox_boot_method;
#define BEBOX_HOBBIT_INSTALLER "installer.img"
enum { BEBOX_HOBBIT_INSTALL_DISKS = 8 };
/* The installer is disk zero, followed by data disks one through seven. */
const char *bebox_hobbit_install_disk(unsigned index);

typedef struct {
    char image[1024], firmware[1024];
    unsigned disk_mb, ram_mb, voodoo_tmu_count;
    int cpu_603e, hobbit, nosound;
    bebox_display_adapter display;
    bebox_setup_source source;
    bebox_boot_method boot;
} bebox_machine_setup;

typedef struct {
    char volume[33];
    uint64_t size_bytes;
    uint64_t fingerprint;
    int requires_firmware;
    int kernel_unreadable;
} bebox_setup_media;

int bebox_setup_inspect_media(const bebox_machine_setup *setup, bebox_setup_media *media,
                              char *error, size_t error_size);
int bebox_setup_check_boot(const bebox_machine_setup *setup, const bebox_setup_media *media,
                           char *error, size_t error_size);

/* Inspect boot media and firmware without creating or modifying any files. */
int bebox_setup_check(const bebox_machine_setup *setup, bebox_setup_media *media,
                      char *error, size_t error_size);

int bebox_setup_resolve_firmware(const char *path, char *resolved, size_t capacity,
                                 char *error, size_t error_size);

/* Validate the selected media, create an installation disk if needed, and
 * save launch settings. Paths are relative to the machine's working directory. */
int bebox_setup_apply(const char *config, const bebox_machine_setup *setup,
                      char *error, size_t error_size);

typedef enum { BEBOX_SETUP_PREPARING, BEBOX_SETUP_COPYING, BEBOX_SETUP_FINISHING } bebox_setup_phase;
enum {
    BEBOX_SETUP_CANCELLED = 1, BEBOX_SETUP_NEEDS_FIRMWARE = -2,
    BEBOX_SETUP_MEDIA_CHANGED = -4
};
typedef struct {
    /* Return nonzero to cancel before the instance is published. */
    int (*report)(void *context, bebox_setup_phase phase, uint64_t copied, uint64_t total);
    void *context;
    const bebox_setup_media *reviewed_media;
} bebox_setup_progress;

int bebox_setup_apply_managed(const char *config, const bebox_machine_setup *setup,
                              const bebox_setup_progress *progress, char *error, size_t error_size);

int bebox_setup_replace_install_cd(const char *config, const char *image,
                                   char *error, size_t error_size);
int bebox_setup_save_boot(const char *config, bebox_boot_method method, const char *directory,
                          char *error, size_t error_size);
int bebox_setup_save_boot_target(const char *config, int disk_only);

typedef struct bebox_live_settings {
    int fast, sound, volume;
} bebox_live_settings;

int bebox_setup_save_live_settings(const char *config, const bebox_live_settings *settings);

typedef struct bebox_hardware_settings {
    unsigned ram_mb;
    int cpu_603e, hobbit, bbvideo, s3, voodoo_tmu_count, net, nat;
    char hd[2][1024], scsi[7][1024];
    char tap[256], netforward[256], joystick[64];
    char serial_port[4][1024];
    char cdide[1024], share[1024], floppy[1024];
    unsigned cdoffset, sharefree;
    int slowide, stoponpanic;
    bebox_boot_method boot;
    int boot_disk_only;
    char rom[1024], romdump[1024];
} bebox_hardware_settings;

int bebox_setup_validate_hardware_boot(const bebox_hardware_settings *settings, const char *directory,
                                      char *error, size_t error_size);

int bebox_hardware_ram_valid(int hobbit, unsigned ram_mb);
/* Cycle through the memory sizes for this model, including wraparound. */
unsigned bebox_hardware_step_ram(int hobbit, unsigned ram_mb, int direction);

/* Save the options managed by the hardware panel. Other settings are retained. */
int bebox_setup_save_hardware_settings(const char *config, const bebox_hardware_settings *settings);
int bebox_setup_load_settings(const char *config, bebox_hardware_settings *hardware,
                              bebox_live_settings *runtime);
int bebox_setup_pending_path(const char *config, char *path, size_t size);
int bebox_setup_load_draft(const char *config, bebox_hardware_settings *hardware,
                          bebox_live_settings *runtime);
int bebox_setup_stage_settings(const char *config, const bebox_hardware_settings *hardware);
int bebox_setup_finish_pending(const char *config, int keep_changes);
/* Either group can be omitted. Both groups are saved in a single transaction. */
int bebox_setup_save_settings(const char *config, const bebox_hardware_settings *hardware,
                              const bebox_live_settings *runtime);

#endif
