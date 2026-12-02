/* Fixed guest memory layout for the HLE kernel loader. */

#ifndef BEBOX_PEF_LOAD_H
#define BEBOX_PEF_LOAD_H

#include <stddef.h>
#include <stdint.h>

#include "core/pef.h"

/* Default guest load addresses observed with -dumpat. */
#define PEF_LOAD_CODE_ADDR   0x003100u
#define PEF_LOAD_DATA_ADDR   0x080000u
#define PEF_LOAD_DATA_LIMIT  0x0c7000u  /* start of resident kernel PEF */
#define PEF_LOAD_WINDOW_END  0x400000u  /* secondary CPU entry trampoline */

typedef enum {
    PEF_LOAD_OK = 0,
    PEF_LOAD_ERR_NO_CODE,
    PEF_LOAD_ERR_COMPRESSED,    /* Unpack failure or wrong injected image length. */
    PEF_LOAD_ERR_MEMORY,
    PEF_LOAD_ERR_RANGE,
    PEF_LOAD_ERR_IMPORT,
    PEF_LOAD_ERR_RELOCATION,
} pef_load_status;

/* All addresses in the result are absolute guest addresses. */
typedef struct {
    uint32_t entry;          /* Entry PC read from guest memory at entry_ptr. */
    uint32_t entry_ptr;      /* Guest address of the entry descriptor. */
    int      entry_valid;
    uint32_t code_addr;
    uint32_t code_size;
    uint32_t data_addr;
    uint32_t data_size;
    uint32_t data_total;
    uint32_t resident;
    uint32_t toc;
    int      data_injected;  /* The data section came from a supplied image. */
    char     err[128];
} pef_load_result;

/* Load the PEF through callbacks that address guest RAM directly.
 * Provide data_image for an already relocated kind-2 section. Otherwise,
 * unpack the PEF data and apply the kernel's relocation records. */
typedef int (*pef_mem_write)(void *user, uint32_t addr, const void *buf,
                             uint32_t len);
typedef int (*pef_mem_read)(void *user, uint32_t addr, void *buf,
                            uint32_t len);

pef_load_status bebox_pef_load(const pef_file *p,
                               const uint8_t *data_image,
                               uint32_t data_image_len,
                               pef_mem_write mem_write,
                               pef_mem_read mem_read,
                               void *user,
                               pef_load_result *out);

/* Resolve the BFS add-on against the loaded kernel and write its data. */
pef_load_status bebox_pef_load_bfs_data(const pef_file *bfs, const pef_file *kernel,
                                        uint32_t kernel_data,
                                        uint32_t code_address, uint32_t data_address,
                                        uint32_t data_limit, pef_mem_write write, void *user);

const char *bebox_pef_load_text(pef_load_status st);

/* Copy a loaded segment from a raw -dumpat RAM image for later injection.
 * Return 0 on success. */
int bebox_pef_extract_loaded_segment(const uint8_t *dump, size_t dump_len,
                                     uint32_t addr, uint32_t len,
                                     uint8_t **out_image);

#endif /* BEBOX_PEF_LOAD_H */
