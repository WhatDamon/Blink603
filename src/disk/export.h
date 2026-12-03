#ifndef BEBOX_DISK_EXPORT_H
#define BEBOX_DISK_EXPORT_H

#include "disk/disk.h"
#include <limits.h>
#include <stdio.h>

typedef struct {
    FILE *file;
    char destination[PATH_MAX], temporary[PATH_MAX];
} bebox_disk_export;

int bebox_disk_export_open(bebox_disk_export *output, const bebox_disk *disk,
                           const char *image, const char *destination);
int bebox_disk_export_close(bebox_disk_export *output, const bebox_disk *disk,
                            const char *image, int complete);

#endif
