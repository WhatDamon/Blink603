#ifndef BEBOX_INSTANCES_H
#define BEBOX_INSTANCES_H

#include <limits.h>
#include <stddef.h>
#include "config/bebox_cfg.h"
#include "config/machine_setup.h"

/* Clipboard consent for the current, locked instance directory. */
int bebox_instance_clipboard_sync(void);
int bebox_instance_save_clipboard_sync(int enabled);

enum { BEBOX_INSTANCE_NAME_SIZE = 96, BEBOX_INSTANCE_ID_SIZE = NAME_MAX + 1 };
#define BEBOX_INSTANCE_CHECKPOINT "bebox.sav"
#define BEBOX_INSTANCE_RESUME_ARG "-instance-resume"
#define BEBOX_INSTANCE_COLD_START_ARG "-instance-cold-start"
#define BEBOX_INSTANCE_DISK_START_ARG "-instance-disk-start"

enum {
    BEBOX_RESUME_UNAVAILABLE = 40,
    BEBOX_RESUME_UNSUPPORTED,
    BEBOX_RESUME_CORRUPT,
    BEBOX_RESUME_MEDIA_UNAVAILABLE,
    BEBOX_RESUME_MEDIA_MISMATCH,
    BEBOX_RESUME_BACKEND_FAILED
};

typedef enum {
    BEBOX_ICON_AUTOMATIC, BEBOX_ICON_PPC_603, BEBOX_ICON_PPC_603E, BEBOX_ICON_HOBBIT,
    BEBOX_ICON_BE_RED_BLUE, BEBOX_ICON_CRT, BEBOX_ICON_TOWER, BEBOX_ICON_TERMINAL,
    BEBOX_ICON_FLOPPY, BEBOX_ICON_DRIVE_STACK, BEBOX_ICON_CIRCUIT_BOARD, BEBOX_ICON_DUAL_CORE,
    BEBOX_ICON_NETWORK, BEBOX_ICON_SIGNAL, BEBOX_ICON_ARCHIVE, BEBOX_ICON_MOSAIC,
    BEBOX_ICON_CLASSIC, BEBOX_ICON_COUNT
} bebox_instance_icon;

typedef struct {
    char id[BEBOX_INSTANCE_ID_SIZE];
    char name[BEBOX_INSTANCE_NAME_SIZE];
    bebox_instance_icon icon;
    unsigned ram_mb;
    int cpu_603e, hobbit, suspended;
    int invalid_name, missing_config, invalid_config;
} bebox_instance;

enum {
    BEBOX_LIBRARY_READY, BEBOX_LIBRARY_SAVED_UNAVAILABLE
};
int bebox_instances_root(char *path, size_t size);
int bebox_instances_save_root(const char *path);
/* The ROM preference is independent of the active instance library. An empty path clears it. */
int bebox_app_load_rom_directory(char *path, size_t capacity);
int bebox_app_save_rom_directory(const char *path);
int bebox_instances_list(const char *root, bebox_instance **items, size_t *count);
/* Check file presence. The restore code validates the contents separately. */
int bebox_instance_has_checkpoint(const char *directory);
int bebox_instance_path(char *path, size_t size, const char *root, const char *id);
int bebox_instance_valid_name(const char *name);
int bebox_instance_read_appearance(const char *directory, char name[BEBOX_INSTANCE_NAME_SIZE],
                                   bebox_instance_icon *icon);
int bebox_instance_save_appearance(const char *directory, const char *name, bebox_instance_icon icon);
int bebox_instance_read_name(const char *directory, char name[BEBOX_INSTANCE_NAME_SIZE]);
int bebox_instance_create(const char *root, const char *name, const bebox_machine_setup *setup,
                          char id[BEBOX_INSTANCE_ID_SIZE], char *error, size_t error_size);
int bebox_instance_create_progress(const char *root, const char *name, const bebox_machine_setup *setup,
                                   const bebox_setup_progress *progress,
                                   char id[BEBOX_INSTANCE_ID_SIZE], char *error, size_t error_size);
/* On incomplete deletion, remaining receives the hidden directory's name. */
int bebox_instance_delete(const char *root, const char *id, const char *name,
                          char remaining[BEBOX_INSTANCE_ID_SIZE]);
void bebox_instance_relativize_path(const char *directory, char *path);
void bebox_instance_relativize_settings(const char *directory, bebox_hardware_settings *settings);
/* A successful lock is held until the returned descriptor is closed. */
int bebox_instance_lock(const char *directory);

#endif
