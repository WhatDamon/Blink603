#include "core/bus.h"

#include <stdlib.h>
#include <string.h>

/* Round RAM down to a 16 MiB boundary and clamp it to 16-256 MiB. */
unsigned bebus_round_ram(unsigned total_mb)
{
    if (total_mb > 256) total_mb = 256;

    unsigned mb = total_mb & ~15u;
    if (mb < 16) mb = 16;
    return mb;
}

static bebus_region *find_region(bebus *b, uint32_t ea, unsigned size)
{
    for (unsigned i = 0; i < b->count; i++) {
        bebus_region *r = &b->region[i];
        if (ea >= r->base && (uint64_t)ea + size <= (uint64_t)r->base + r->size)
            return r;
    }
    return NULL;
}

static uint32_t load_be(const uint8_t *p, unsigned size)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < size; i++) v = (v << 8) | p[i];
    return v;
}

static void store_be(uint8_t *p, unsigned size, uint32_t val)
{
    for (unsigned i = 0; i < size; i++)
        p[size - 1 - i] = (uint8_t)(val >> (8 * i));
}

int bebus_read(bebus *b, uint32_t ea, unsigned size, uint32_t *out)
{
    if (size != 1 && size != 2 && size != 4) return BEBUS_BAD_SIZE;

    bebus_region *r = find_region(b, ea, size);
    if (r) {
        *out = load_be(r->mem + (ea - r->base), size);
        return BEBUS_OK;
    }

    b->unmapped_reads++;
    b->last_unmapped_ea    = ea;
    b->last_unmapped_write = 0;

    /* Unmapped reads are silent. The mailbox, ROM window, and first 256 bytes
     * of PCI config space read as zero. Other addresses read as all ones. */
    if (ea >= BEBUS_MAILBOX_BASE && ea < BEBUS_PCI_BASE)
        *out = BEBUS_FILL_PCI;
    else if (ea >= BEBUS_PCI_BASE && ea < BEBUS_PCI_BASE + 0x100)
        *out = BEBUS_FILL_PCI;
    else if (ea >= BEBUS_ROM_BASE)
        *out = BEBUS_FILL_PCI;
    else
        *out = BEBUS_FILL_RAM_TOP;

    return BEBUS_UNMAPPED;
}

int bebus_write(bebus *b, uint32_t ea, unsigned size, uint32_t val)
{
    if (size != 1 && size != 2 && size != 4) return BEBUS_BAD_SIZE;

    bebus_region *r = find_region(b, ea, size);
    if (r) {
        if (r->read_only) return BEBUS_ROM_WRITE;
        store_be(r->mem + (ea - r->base), size, val);
        return BEBUS_OK;
    }

    /* Ignore unmapped writes. */
    b->unmapped_writes++;
    b->last_unmapped_ea    = ea;
    b->last_unmapped_write = 1;
    return BEBUS_UNMAPPED;
}

int bebus_map(bebus *b, uint32_t base, uint32_t size, uint8_t *mem,
              int read_only, const char *name)
{
    if (b->count >= BEBUS_MAX_REGIONS) return -1;
    if (size == 0) return -1;

    bebus_region *r = &b->region[b->count++];
    r->base      = base;
    r->size      = size;
    r->mem       = mem;
    r->read_only = read_only;
    r->name      = name;
    return 0;
}

int bebus_init(bebus *b, unsigned total_mb)
{
    memset(b, 0, sizeof(*b));

    const unsigned mb = bebus_round_ram(total_mb);
    b->ram_size = mb << 20;
    b->ram      = calloc(1, b->ram_size);
    if (!b->ram) {
        b->ram_size = 0;
        return -1;
    }

    /* The fixed ROM buffer reads as 0xff before an image is loaded. */
    b->rom = malloc(BEBUS_ROM_SIZE);
    if (!b->rom) {
        free(b->ram);
        b->ram = NULL;
        b->ram_size = 0;
        return -1;
    }
    memset(b->rom, 0xff, BEBUS_ROM_SIZE);

    if (bebus_map(b, BEBUS_RAM_BASE, b->ram_size, b->ram, 0, "ram") != 0)
        goto fail;
    if (bebus_map(b, BEBUS_ROM_BASE, BEBUS_ROM_SIZE, b->rom, 1, "rom") != 0)
        goto fail;

    return 0;

fail:
    bebus_free(b);
    return -1;
}

int bebus_set_rom(bebus *b, const void *data, size_t len)
{
    if (!data || len == 0) {
        b->rom_present = 0;
        return 0;
    }
    if (len > BEBUS_ROM_SIZE) len = BEBUS_ROM_SIZE;
    memcpy(b->rom, data, len);
    b->rom_present = 1;
    return 0;
}

void bebus_free(bebus *b)
{
    free(b->ram);
    free(b->rom);
    b->ram = NULL;
    b->rom = NULL;
    b->count = 0;
}

static int bus_read_cb(void *user, uint32_t ea, unsigned size, uint32_t *out)
{
    /* Unmapped accesses return fill values instead of raising a CPU bus fault. */
    bebus_read((bebus *)user, ea, size, out);
    return 0;
}

static int bus_write_cb(void *user, uint32_t ea, unsigned size, uint32_t val)
{
    bebus_write((bebus *)user, ea, size, val);
    return 0;
}

void bebus_attach(bebus *b, ppc_state *s)
{
    s->bus.user      = b;
    s->bus.read      = bus_read_cb;
    s->bus.write     = bus_write_cb;
    s->bus.translate = NULL;
}
