/* PCI configuration space. Devices handle their own BAR apertures.
 * Voodoo stores PCI byte order. config_byte_offset translates the legacy
 * internal COMMAND and BAR layout used by the other devices. */

#include "core/pci.h"
#include "core/voodoo.h"

#include <stdio.h>
#include <string.h>

void pci_reset(pci_bus *b)
{
    memset(b, 0, sizeof(*b));
}

int pci_claims(uint32_t ea)
{
    return ea >= 0xC0000000u && ea < 0xC0000400u;
}

void pci_add(pci_bus *b, const char *name,
             uint16_t vendor, uint16_t device,
             uint8_t revision, uint8_t base_class, uint8_t subclass,
             unsigned devnum)
{
    if (b->count >= PCI_MAX_DEV) return;

    pci_func *f = &b->fn[b->count];
    memset(f, 0, sizeof(*f));
    f->present = 1;
    /* Use count * 8 when the caller requests automatic device numbering. */
    f->devnum = (devnum == (unsigned)-1) ? (unsigned)(b->count * 8)
                                         : devnum;
    if (name) {
        strncpy(f->name, name, sizeof(f->name) - 1);
    }

    f->cfg[0x00] = (uint8_t)(vendor & 0xff);
    f->cfg[0x01] = (uint8_t)(vendor >> 8);
    f->cfg[0x02] = (uint8_t)(device & 0xff);
    f->cfg[0x03] = (uint8_t)(device >> 8);

    /* Config bytes 0x08-0x0b hold revision, programming interface, subclass,
     * and base class in that order. BeOS matches drivers by class and subclass. */
    f->cfg[0x08] = revision;      /* revision id */
    f->cfg[0x09] = 0x00;
    f->cfg[0x0a] = subclass;      /* subclass */
    f->cfg[0x0b] = base_class;    /* base class */

    f->cfg[0x0e] = 0x47;          /* Direct-aperture header byte. */
    f->cfg[0x0f] = 0x01;

    /* Unimplemented BARs read back as all ones. */
    for (unsigned i = 0x10; i < 0x28; i++) f->cfg[i] = 0xff;

    b->count++;

    if (b->count <= 8) {
        fprintf(stderr, "pci: %u: %s %04x:%04x rev %u class %02x%02x\n",
                (unsigned)(b->count - 1), name ? name : "?",
                vendor, device, revision, base_class, subclass);
    }
}

int pci_add_voodoo(pci_bus *b, const voodoo_state *v)
{
    if (b->count >= PCI_MAX_DEV) return -1;
    const int slot = b->count;
    pci_add(b, "voodoo", 0x121a, 0x0001, 2, 0x04, 0x00, 0x70);
    pci_func *f = &b->fn[slot];
    f->is_voodoo = 1;
    b->voodoo = v;
    f->cfg[0x0e] = 0;
    f->cfg[0x0f] = 0;
    memset(f->cfg + 0x10, 0, 0x18);
    f->cfg[0x10] = 8;  /* Prefetchable, 16 MiB BAR. */
    return slot;
}

int pci_add_bbvideo(pci_bus *b)
{
    if (b->count >= PCI_MAX_DEV) return -1;
    const int slot = b->count;
    pci_add(b, "bbvideo", 0xbebe, 1, 1, 3, 0x80, 0x80);
    pci_func *f = &b->fn[slot];
    f->is_bbvideo = 1;
    /* Firmware needs a type 0 header to discover the BARs. */
    f->cfg[0x0e] = 0;
    f->cfg[0x0f] = 0;
    memset(f->cfg + 0x10, 0, 0x18);
    f->cfg[0x10] = 8;
    return slot;
}

int pci_select_s3(pci_bus *b)
{
    for (int i = 0; i < b->count; ++i) {
        pci_func *f = &b->fn[i];
        if (!f->present || f->devnum != 0x68) continue;
        if (f->is_s3) return 0;
        if (strcmp(f->name, "cirrus")) return -1;
        strcpy(f->name, "s3");
        f->is_s3 = 1;
        f->cfg[0] = 0x33;
        f->cfg[1] = 0x53;
        f->cfg[2] = 0xc0;
        f->cfg[3] = 0x88;
        f->cfg[0x0e] = f->cfg[0x0f] = 0;
        f->cfg[0x3d] = 1;
        memset(f->cfg + 0x10, 0, 0x18);
        return 0;
    }
    return -1;
}

static unsigned find_config_slot(const pci_bus *b, unsigned devnum)
{
    for (int i = 0; i < b->count; i++) {
        if (b->fn[i].present && b->fn[i].devnum == devnum)
            return (unsigned)i;
    }
    return PCI_MAX_DEV;
}

/* Other functions still use the legacy HLE byte order for COMMAND and BARs. */
static unsigned config_byte_offset(const pci_func *f, unsigned reg)
{
    if (f->is_voodoo || f->is_bbvideo) return reg;
    if (reg == 4 || reg == 5) return reg ^ 1u;
    if (reg >= 0x10 && reg < 0x28) return reg ^ 3u;
    return reg;
}

static int config_io_range(uint16_t port, unsigned size)
{
    return port >= 0xcf8 && port <= 0xcff &&
           (size == 1 || size == 2 || size == 4) &&
           (port & (size - 1u)) == 0;
}

static unsigned config_io_slot(const pci_bus *b)
{
    if ((b->config_address & 0x80ff0000u) != 0x80000000u)
        return PCI_MAX_DEV;
    return find_config_slot(b, (b->config_address >> 8) & 0xffu);
}

/* Firmware probes BARs through CF8/CFC. Keep the direct HLE table's legacy
 * storage layout, but apply the physical devices' masks on this path. */
static int firmware_bar(const pci_func *f, unsigned reg, uint32_t *mask, uint32_t *flags)
{
    if (reg < 0x10 || reg >= 0x28 || f->is_bbvideo || f->is_voodoo) return 0;
    *mask = *flags = 0;
    switch (f->devnum) {
    case 0x00:
    case 0x58:
        return 1;
    case 0x60:
        if (reg < 0x18) {
            *mask = 0xffffff00u;
            *flags = reg < 0x14 ? 1u : 0u;
        }
        return 1;
    case 0x68:
        if (reg < 0x14) {
            *mask = f->is_s3 ? 0xff800000u : 0xff000000u;
            *flags = f->is_s3 ? 0 : 8;
        }
        return 1;
    default:
        return 0;
    }
}

int pci_io_read(const pci_bus *b, uint16_t port, unsigned size, unsigned cpu, uint32_t *value)
{
    if (!config_io_range(port, size)) return 0;
    uint32_t result = 0;
    const unsigned slot = config_io_slot(b);
    const unsigned reg = (b->config_address & 0xfcu) + (port & 3u);
    for (unsigned i = 0; i < size; i++) {
        uint8_t byte = 0xff;
        if (port == 0xcf8 && size == 4)
            byte = (uint8_t)(b->config_address >> (8u * i));
        else if (port >= 0xcfc && slot < (unsigned)b->count) {
            const pci_func *f = &b->fn[slot];
            const unsigned lane = reg + i;
            if (f->is_voodoo && lane >= 0x4c && lane < 0x50)
                byte = (uint8_t)(voodoo_status(b->voodoo) >> (8 * (lane - 0x4c)));
            else
                byte = f->cfg[config_byte_offset(f, lane)];
            uint32_t mask, flags;
            if (firmware_bar(f, lane, &mask, &flags)) {
                const unsigned shift = 8u * (lane & 3u);
                byte = (uint8_t)((byte & (mask >> shift)) | (flags >> shift));
            }
            if (lane == 0x0e && !f->is_bbvideo && f->devnum <= 0x68) byte = 0;
            /* MPC105 PICR1[CF_MP_ID] reflects the initiating CPU. */
            if (f->devnum == 0 && reg + i == 0xa9)
                byte = (byte & 0x7f) | (cpu == 1 ? 0x80 : 0);
        }
        result = (result << 8) | byte;
    }
    *value = result;
    return 1;
}

int pci_io_write(pci_bus *b, uint16_t port, unsigned size, uint32_t value)
{
    if (!config_io_range(port, size)) return 0;
    /* Convert the CPU's big-endian value to PCI byte lanes. */
    uint32_t little = 0;
    for (unsigned i = 0; i < size; i++) {
        little = (little << 8) | (value & 0xffu);
        value >>= 8;
    }
    if (port == 0xcf8 && size == 4) {
        b->config_address = little;
    } else if (port >= 0xcfc) {
        const unsigned slot = config_io_slot(b);
        const unsigned reg = (b->config_address & 0xfcu) + (port & 3u);
        if (slot < (unsigned)b->count) {
            pci_func *f = &b->fn[slot];
            uint32_t mask, flags;
            if (firmware_bar(f, reg, &mask, &flags)) {
                for (unsigned i = 0; i < size; ++i) {
                    const unsigned shift = 8u * ((reg + i) & 3u);
                    const uint8_t byte = (uint8_t)((little >> (8u * i)) & (mask >> shift));
                    f->cfg[config_byte_offset(f, reg + i)] = byte | (uint8_t)(flags >> shift);
                }
            } else {
                pci_write_slot(b, slot, reg, little, size);
            }
        }
    }
    return 1;
}

/* The 0xc0000000 aperture exposes eight bytes per slot. Match slot * 8
 * against devnum to handle sparse slots. Use the slot/offset API for
 * registers beyond the aperture. */
static int pci_locate(const pci_bus *b, uint32_t ea,
                      unsigned *fn, unsigned *cfg_off)
{
    if (!pci_claims(ea)) return 0;
    const uint32_t rel = ea - 0xC0000000u;

    const unsigned devnum = (unsigned)(rel & ~7u);
    *cfg_off = (unsigned)(rel & 7u);

    *fn = find_config_slot(b, devnum);
    /* SST-1 and bbvideo configuration use CF8/CFC only. */
    return *fn < PCI_MAX_DEV && !b->fn[*fn].is_voodoo && !b->fn[*fn].is_bbvideo;
}

int pci_cfg_read(const pci_bus *b, uint32_t ea, uint8_t *out)
{
    unsigned fn, cfg_off;
    if (!pci_locate(b, ea, &fn, &cfg_off)) return 0;
    if (fn >= (unsigned)b->count || !b->fn[fn].present) return 0;
    if (cfg_off >= PCI_CFG_SIZE) return 0;
    *out = b->fn[fn].cfg[cfg_off];
    return 1;
}

static void accelerator_config_write(pci_func *f, unsigned reg, uint32_t value,
                                unsigned size)
{
    static const uint8_t writable[PCI_CFG_SIZE] = {
        [0x04] = 0x47, [0x05] = 0x01, [0x0c] = 0xff, [0x0d] = 0xff,
        [0x13] = 0xff, [0x3c] = 0xff,
        [0x40] = 0xff, [0x41] = 0xff, [0x42] = 0xff, [0x43] = 0xff,
        [0x44] = 0xff, [0x45] = 0xff, [0x46] = 0xff, [0x47] = 0xff,
        [0x48] = 0xff, [0x49] = 0xff, [0x4a] = 0xff, [0x4b] = 0xff,
    };
    for (unsigned i = 0; i < size && reg + i < PCI_CFG_SIZE; i++) {
        const unsigned offset = reg + i;
        const uint8_t mask = f->is_bbvideo && offset >= 0x40 ? 0 : writable[offset];
        uint8_t *byte = &f->cfg[reg + i];
        *byte = (uint8_t)((*byte & ~mask) | ((value >> (8u * i)) & mask));
    }
}

int pci_cfg_write(pci_bus *b, uint32_t ea, uint32_t val, unsigned size)
{
    unsigned fn, cfg_off;
    if (!size || size > 4) return 0;
    if (!pci_locate(b, ea, &fn, &cfg_off)) return 0;
    if (fn >= (unsigned)b->count || !b->fn[fn].present) return 0;
    if (cfg_off >= PCI_CFG_SIZE) return 0;

    /* The final log field is the access width in bytes. */
    if (b->verbose)
        printf("pci: write %s reg %02x = %08x (%u)\n",
               b->fn[fn].name, cfg_off, val, size);

    if (!(cfg_off == 0x04 || (cfg_off >= 0x10 && cfg_off < 0x28)))
        return 1;

    /* Store the bytes in the order supplied by the machine bus. */
    for (unsigned i = 0; i < size; i++) {
        const unsigned o = cfg_off + i;
        if (o >= PCI_CFG_SIZE) break;
        b->fn[fn].cfg[o] = (uint8_t)(val >> (8u * (size - 1u - i)));
    }
    return 1;
}

int pci_write_slot(pci_bus *b, unsigned slot, unsigned reg,
                   uint32_t val, unsigned size)
{
    if (!b || !size || size > 4) return 0;
    if (slot >= (unsigned)b->count || !b->fn[slot].present) return 0;
    if (reg >= PCI_CFG_SIZE) return 0;

    if (b->verbose)
        printf("pci: write %s reg %02x = %08x (%u)\n",
               b->fn[slot].name, reg, val, size);

    if (b->fn[slot].is_voodoo || b->fn[slot].is_bbvideo) {
        accelerator_config_write(&b->fn[slot], reg, val, size);
        return 1;
    }

    /* Preserve the legacy storage layout while applying PCI byte write masks. */
    pci_func *f = &b->fn[slot];
    if (reg >= 4 && reg < 8) {
        for (unsigned i = 0; i < size && reg + i < 6; i++) {
            const unsigned lane = reg + i;
            const unsigned mask = lane == 4 ? 0x47u : 0x01u;
            f->cfg[config_byte_offset(f, lane)] = (uint8_t)((val >> (8 * i)) & mask);
        }
        return 1;
    }

    if (!(reg == 0x04 || (reg >= 0x10 && reg < 0x28)))
        return 1;

    for (unsigned i = 0; i < size; i++) {
        const unsigned o = reg + i;
        if (o >= PCI_CFG_SIZE) break;
        b->fn[slot].cfg[o] = (uint8_t)(val >> (8u * (size - 1u - i)));
    }
    return 1;
}
