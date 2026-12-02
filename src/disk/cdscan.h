#ifndef BEBOX_CDSCAN_H
#define BEBOX_CDSCAN_H

#include <stdio.h>
#include <stdint.h>

/* Print the optical layout and extract recognized Be boot ROM containers. */
int bebox_cdscan(const char *path, FILE *out);
int bebox_cdextract(const char *path, uint32_t first, uint32_t count,
                    const char *destination, FILE *report);

#endif
