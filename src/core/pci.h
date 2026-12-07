/* PCI function registration and configuration space. */

#ifndef BEBOX_PCI_H
#define BEBOX_PCI_H

#include <stdint.h>

#define PCI_MAX_DEV    8
#define PCI_CFG_SIZE   0x100u

struct voodoo_state;

typedef struct {
    /* PCI byte order. Legacy functions keep COMMAND and BARs in internal order. */
    uint8_t  cfg[PCI_CFG_SIZE];
    int      present;
    int      is_bbvideo;
    int      is_voodoo;  /* Native PCI config bytes and SST-1 write masks. */
    int      is_s3;
    /* Configuration selection key (slot * 8). Device slots can be sparse. */
    unsigned devnum;
    char     name[12];      /* Device name for diagnostics. */
} pci_func;

typedef struct {
    pci_func fn[PCI_MAX_DEV];
    int      count;
    uint32_t config_address;
    int      verbose;
    const struct voodoo_state *voodoo;
} pci_bus;

void pci_reset(pci_bus *b);

/* Pass (unsigned)-1 to use count * 8 as the device number. */
void pci_add(pci_bus *b, const char *name,
             uint16_t vendor, uint16_t device,
             uint8_t revision, uint8_t base_class, uint8_t subclass,
             unsigned devnum);

int pci_add_voodoo(pci_bus *b, const struct voodoo_state *v);
int pci_add_bbvideo(pci_bus *b);
int pci_select_s3(pci_bus *b);

/* MPC105 configuration address/data port accesses, in guest byte order. */
int pci_io_read(const pci_bus *b, uint16_t port, unsigned size, unsigned cpu, uint32_t *value);
int pci_io_write(pci_bus *b, uint16_t port, unsigned size, uint32_t value);

/* Read one byte from the 0xc0000000 slot aperture. Return 1 if claimed. */
int pci_cfg_read(const pci_bus *b, uint32_t ea, uint8_t *out);
/* Pass the original access width (1, 2, or 4) to log one line per write. */
int pci_cfg_write(pci_bus *b, uint32_t ea, uint32_t val, unsigned size);

/* Direct slot/offset access for HLE setup and indexed configuration cycles. */
int pci_write_slot(pci_bus *b, unsigned slot, unsigned reg,
                   uint32_t val, unsigned size);

int pci_claims(uint32_t ea);

#endif /* BEBOX_PCI_H */
