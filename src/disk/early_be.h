#ifndef BLINK603_EARLY_BE_H
#define BLINK603_EARLY_BE_H

#include "disk/disk.h"

/* List or extract a raw DR6/DR8 volume. Return -1 for other media. */
int early_be_export(bebox_disk *disk, const char *image, const char *path, const char *destination);

#endif
