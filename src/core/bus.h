/* BeBox physical address decoding for RAM, boot ROM, PCI configuration,
 * and the CPU mailbox. The CPU interpreter accesses it through ppc_bus. */

#ifndef BEBOX_BUS_H
#define BEBOX_BUS_H

#include <stdint.h>
#include <stddef.h>

#include "cpu/ppc.h"

/* CPU clocks for Dual603-66 and Dual603e-133. These also set the -seconds
 * instruction budget. */
#define BEBUS_CLOCK_HZ      66666666u
#define BEBUS_CLOCK_HZ_603  66666666u
#define BEBUS_CLOCK_HZ_603E 133333333u

#define BEBUS_RAM_BASE      0x00000000u
#define BEBUS_RAM_MAX       0x10000000u   /* 256 MiB SIMM limit. */
#define BEBUS_ROM_BASE      0xfff00000u
#define BEBUS_ROM_SIZE      0x00200000u
#define BEBUS_RESET_PC      0xfff00100u
#define BEBUS_PCI_BASE      0x80000000u
#define BEBUS_MAILBOX_BASE  0x7ffff000u   /* Interprocessor mailbox. */

#define BEBUS_FILL_RAM_TOP  0xffffffffu
#define BEBUS_FILL_PCI      0x00000000u

/* Bus access outcomes used by diagnostics. */
typedef enum {
    BEBUS_OK = 0,
    BEBUS_UNMAPPED,    /* Reads return fill values, and writes are discarded. */
    BEBUS_ROM_WRITE,
    BEBUS_BAD_SIZE     /* Only 1-, 2-, and 4-byte accesses are supported. */
} bebus_status;

typedef struct {
    uint32_t base;
    uint32_t size;
    uint8_t *mem;
    int      read_only;
    const char *name;   /* Diagnostic label. */
} bebus_region;

#define BEBUS_MAX_REGIONS 16

typedef struct {
    bebus_region region[BEBUS_MAX_REGIONS];
    unsigned     count;

    uint8_t *ram;
    uint32_t ram_size;

    uint8_t *rom;
    int      rom_present; /* Clear when booting without ROM. */

    uint64_t unmapped_reads;
    uint64_t unmapped_writes;
    uint32_t last_unmapped_ea;
    int      last_unmapped_write;

    int verbose;
} bebus;

/* Allocate RAM and the fixed ROM buffer. Return 0 on success. */
int  bebus_init(bebus *b, unsigned total_mb);

/* Pass NULL for a ROM-less boot. */
int  bebus_set_rom(bebus *b, const void *data, size_t len);

/* Map a memory region. Return 0 on success. */
int  bebus_map(bebus *b, uint32_t base, uint32_t size, uint8_t *mem,
               int read_only, const char *name);

void bebus_free(bebus *b);

/* Install the bus callbacks on a CPU. */
void bebus_attach(bebus *b, ppc_state *s);

int bebus_read(bebus *b, uint32_t ea, unsigned size, uint32_t *out);
int bebus_write(bebus *b, uint32_t ea, unsigned size, uint32_t val);

/* Return the RAM size in MiB after rounding and clamping. */
unsigned bebus_round_ram(unsigned total_mb);

#endif /* BEBOX_BUS_H */
