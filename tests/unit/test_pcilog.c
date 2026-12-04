/*
 * Match the original verbose PCI write log. The final parenthesized number is the
 * access width in bytes.
 */
#include "core/pci.h"
#include "core/machine.h"

#include <stdio.h>
#include <string.h>

static int failures, checks;
#define CHECK(cond)                                                       \
    do {                                                                  \
        checks++;                                                         \
        if (!(cond)) { failures++;                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); }      \
    } while (0)
#define CHECK_EQ(a, b)                                                    \
    do {                                                                  \
        checks++;                                                         \
        long va_ = (long)(a), vb_ = (long)(b);                            \
        if (va_ != vb_) { failures++;                                     \
            printf("FAIL %s:%d: got %ld want %ld\n",                      \
                   __FILE__, __LINE__, va_, vb_); }                       \
    } while (0)

static void test_basic(void)
{
    pci_bus b;
    pci_reset(&b);
    CHECK_EQ(b.count, 0);
    CHECK_EQ(b.verbose, 0);
    CHECK(pci_claims(0xC0000000u));
    CHECK(pci_claims(0xC00003ffu));
    CHECK(!pci_claims(0xC0000400u));
    CHECK(!pci_claims(0xBFFFFFFFu));
}

static void test_width_and_protect(void)
{
    pci_bus b;
    pci_reset(&b);
    pci_add(&b, "mpc105", 0x1057, 0x0001, 0x00, 0x06, 0x00, (unsigned)-1);

    /*
     * BAR0 writes store the most significant byte first: 0x10000000 becomes 10 00
     * 00 00.
     */
    pci_write_slot(&b, 0, 0x10, 0x10000000u, 4);
    CHECK_EQ(b.fn[0].cfg[0x10], 0x10);
    CHECK_EQ(b.fn[0].cfg[0x11], 0x00);
    CHECK_EQ(b.fn[0].cfg[0x12], 0x00);
    CHECK_EQ(b.fn[0].cfg[0x13], 0x00);

    const uint8_t v0 = b.fn[0].cfg[0x00];
    pci_write_slot(&b, 0, 0x00, 0xdeadbeefu, 4);
    CHECK_EQ(b.fn[0].cfg[0x00], v0);

    CHECK_EQ(pci_write_slot(&b, 0, 0x10, 0, 0), 0);
    CHECK_EQ(pci_write_slot(&b, 0, 0x10, 0, 5), 0);

    CHECK_EQ(pci_write_slot(&b, 9, 0x10, 0, 4), 0);
    CHECK_EQ(pci_write_slot(&b, 0, 0x100, 0, 4), 0);
}

static void test_orig_mpc105_table(void)
{
    pci_bus b;
    pci_reset(&b);
    pci_add(&b, "mpc105", 0x1057, 0x0001, 0x00, 0x06, 0x00, (unsigned)-1);

    struct { unsigned reg; uint32_t val; unsigned size; } tbl[] = {
        { 0x80, 0x00000000u, 1 },
        { 0x88, 0x00000000u, 1 },
        { 0x90, 0x0000001fu, 1 },
        { 0x98, 0x00000000u, 1 },
        { 0xa8, 0xff842c13u, 4 },
        { 0xac, 0x00048608u, 4 },
        { 0xf0, 0x118effffu, 4 },
        { 0xf4, 0x07240727u, 4 },
        { 0xf8, 0x00012292u, 4 },
        { 0xfc, 0x00000000u, 4 },
    };
    /*
     * The original accepts writes to these MPC105 private registers. This check
     * covers acceptance, with the byte layout covered separately.
     */
    for (unsigned i = 0; i < sizeof tbl / sizeof tbl[0]; i++) {
        const int rc = pci_write_slot(&b, 0, tbl[i].reg, tbl[i].val, tbl[i].size);
        CHECK_EQ(rc, 1);
    }
}

/* Registration order follows the original .rdata names table. */
static void test_names(void)
{
    pci_bus b;
    pci_reset(&b);
    pci_add(&b, "mpc105", 0x1057, 0x0001, 0x00, 0x06, 0x00, (unsigned)-1);
    pci_add(&b, "ncr53c810", 0x1000, 0x0001, 0x00, 0x01, 0x00, (unsigned)-1);
    pci_add(&b, "cirrus", 0x1013, 0x00a8, 0x00, 0x03, 0x00, (unsigned)-1);
    pci_add(&b, "bbvideo", 0xbebe, 0x0001, 0x01, 0x03, 0x80, (unsigned)-1);
    CHECK_EQ(b.count, 4);
    CHECK(strcmp(b.fn[0].name, "mpc105") == 0);
    CHECK(strcmp(b.fn[1].name, "ncr53c810") == 0);
    CHECK(strcmp(b.fn[2].name, "cirrus") == 0);
    CHECK(strcmp(b.fn[3].name, "bbvideo") == 0);
}

/*
 * Original FUN_00403d00 initializes PCI identity descriptors. Offsets +0x04, +0x08
 * and +0x0a hold devnum, vendor and device. Bytes +0x10-0x13 hold revision,
 * programming interface, subclass and base class.
 */
static void test_identity_table(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }

    /* NE2000 registration requires machine_enable_net. */
    CHECK_EQ(m.pci.count, 4);

    /* The vendor and device IDs are little-endian in the configuration header. */
    struct { const char *name; unsigned devnum; uint8_t rev, base, sub;
             uint8_t vend0, vend1, dev0, dev1; } want[] = {
        { "mpc105",     0x00u, 1, 0x06, 0x00, 0x57, 0x10, 0x01, 0x00 },
        { "sio",        0x58u, 3, 0x06, 0x01, 0x86, 0x80, 0x84, 0x04 },
        { "ncr53c810",  0x60u, 1, 0x01, 0x00, 0x00, 0x10, 0x01, 0x00 },
        { "cirrus",     0x68u, 0, 0x03, 0x00, 0x13, 0x10, 0xa8, 0x00 },
    };

    for (size_t i = 0; i < sizeof(want)/sizeof(want[0]); i++) {
        const pci_func *f = &m.pci.fn[i];
        CHECK(strcmp(f->name, want[i].name) == 0);
        CHECK_EQ(f->devnum, want[i].devnum);
        /*
         * The MPC105 descriptor's little-endian class word 0x06000001 gives
         * cfg[0x08..0x0b] = 01 00 00 06.
         */
        CHECK_EQ(f->cfg[0x08], want[i].rev);
        CHECK_EQ(f->cfg[0x09], 0x00);
        CHECK_EQ(f->cfg[0x0a], want[i].sub);
        CHECK_EQ(f->cfg[0x0b], want[i].base);
        CHECK_EQ(f->cfg[0x00], want[i].vend0);
        CHECK_EQ(f->cfg[0x01], want[i].vend1);
        CHECK_EQ(f->cfg[0x02], want[i].dev0);
        CHECK_EQ(f->cfg[0x03], want[i].dev1);
    }

    machine_free(&m);
}

/* The HLE initialization performs 11 attribute writes and six pairs of BAR probes. */
static void test_boot_init(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }
    m.pci.verbose = 1;

    const int n0 = m.pci.count;
    CHECK_EQ(machine_pci_boot_init(&m), 0);

    CHECK_EQ(m.pci.fn[0].cfg[0x10], 0x00);
    CHECK_EQ(m.pci.fn[0].cfg[0x11], 0x00);
    CHECK_EQ(m.pci.fn[0].cfg[0x12], 0x00);
    CHECK_EQ(m.pci.fn[0].cfg[0x13], 0x00);
    CHECK_EQ(m.pci.count, n0);
    CHECK(machine_pci_boot_init(NULL) < 0);

    machine_free(&m);
}

/*
 * The aperture at 0xc0000000 selects devices by devnum. Each slot exposes only its
 * first eight configuration bytes.
 */
static void test_devnum(void)
{
    pci_bus b; pci_reset(&b);
    pci_add(&b, "mpc105",    0x1057, 0x0001, 0x00, 0x06, 0x00, (unsigned)-1);
    pci_add(&b, "ncr53c810", 0x1000, 0x0001, 0x00, 0x01, 0x00, (unsigned)-1);
    pci_add(&b, "cirrus",    0x1013, 0x00a8, 0x00, 0x03, 0x00, (unsigned)-1);
    pci_add(&b, "bbvideo",   0xbebe, 0x0001, 0x01, 0x03, 0x80, (unsigned)-1);

    CHECK_EQ(b.fn[0].devnum, 0u);
    CHECK_EQ(b.fn[1].devnum, 8u);
    CHECK_EQ(b.fn[2].devnum, 16u);
    CHECK_EQ(b.fn[3].devnum, 24u);

    static const uint8_t want[4] = { 0x57, 0x00, 0x13, 0xbe };
    uint8_t v = 0;
    for (unsigned s = 0; s < 4; s++) {
        CHECK(pci_cfg_read(&b, 0xC0000000u + s * 8u, &v));
        CHECK_EQ(v, want[s]);
    }

    /* Offset 8 is already outside the per-slot aperture. */
    CHECK(!pci_cfg_read(&b, 0xC0000000u + 0x80u, &v));

    /* The original gives the SIO an explicit devnum of 0x58. */
    pci_add(&b, "sio", 0x8086, 0x0484, 0x00, 0x06, 0x00, 0x58u);
    CHECK_EQ(b.fn[4].devnum, 0x58u);
    CHECK(pci_cfg_read(&b, 0xC0000000u + 0x58u, &v));
    CHECK_EQ(v, 0x86u);

    CHECK(!pci_cfg_read(&b, 0xC0000000u + 0x70u, &v));
}

/* Validate device configuration after the ROM-free boot initialization. */
static void test_boot_sequence(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }

    CHECK_EQ(m.pci.count, 4);
    CHECK_EQ(strcmp(m.pci.fn[1].name, "sio"), 0);

    CHECK_EQ(machine_pci_boot_init(&m), 0);

    /*
     * The HLE boot parameter table contains four entries even though five PCI
     * functions are registered. machine_build_boot_params constructs the table.
     */
    CHECK_EQ(machine_build_boot_params(&m, MACH_BOOT_SCSI, 0), 0);
    CHECK_EQ(m.pci_table_funcs, 4);

    int scsi = -1;
    for (int i = 0; i < m.pci.count; i++)
        if (strcmp(m.pci.fn[i].name, "ncr53c810") == 0) { scsi = i; break; }
    CHECK(scsi >= 0);
    if (scsi >= 0) {
        const pci_func *f = &m.pci.fn[scsi];
        /*
         * Multi-byte COMMAND and BAR writes place the highest byte at the first
         * register.
         */
        CHECK_EQ(f->cfg[0x10], 0x00);
        CHECK_EQ(f->cfg[0x11], 0x00);
        CHECK_EQ(f->cfg[0x12], 0xf0);
        CHECK_EQ(f->cfg[0x13], 0x01);
        CHECK_EQ(f->cfg[0x14], 0x11);
        CHECK_EQ(f->cfg[0x15], 0x00);
        CHECK_EQ(f->cfg[0x16], 0x00);
        CHECK_EQ(f->cfg[0x17], 0x00);
        CHECK_EQ(f->cfg[0x04], 0x01);
        CHECK_EQ(f->cfg[0x05], 0x47);
    }

    int vga = -1;
    for (int i = 0; i < m.pci.count; i++)
        if (strcmp(m.pci.fn[i].name, "cirrus") == 0) { vga = i; break; }
    CHECK(vga >= 0);
    if (vga >= 0) {
        const pci_func *f = &m.pci.fn[vga];
        /* BAR0 = 0x10000000 -> 10 00 00 00 */
        CHECK_EQ(f->cfg[0x10], 0x10);
        CHECK_EQ(f->cfg[0x11], 0x00);
        CHECK_EQ(f->cfg[0x12], 0x00);
        CHECK_EQ(f->cfg[0x13], 0x00);
        CHECK_EQ(f->cfg[0x04], 0x00);
        CHECK_EQ(f->cfg[0x05], 0x03);
    }

    machine_free(&m);
}

static uint32_t read_bus_word(machine *m, uint32_t address)
{
    uint32_t value = 0;
    CHECK_EQ(m->cpu.bus.read(m->cpu.bus.user, address, 4, &value), 0);
    return value;
}

static void test_voodoo_pci(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, 0x80000cf8u, 4, 0x00700080u), 0);
    CHECK_EQ(read_bus_word(&m, 0x80000cfcu), UINT32_MAX);
    CHECK_EQ(machine_enable_voodoo(&m, 2), 0);
    CHECK_EQ(machine_enable_voodoo(&m, 1), 0);
    CHECK_EQ(m.pci.count, 5);
    CHECK_EQ(m.voodoo_tmu_count, 1);
    CHECK_EQ(read_bus_word(&m, 0x80000cfcu), 0x1a120100u);
    CHECK_EQ(read_bus_word(&m, 0xc0000070u), UINT32_MAX);
    CHECK_EQ(read_bus_word(&m, 0xd1000214u), UINT32_MAX);
    CHECK_EQ(machine_pci_boot_init(&m), 0);
    CHECK_EQ(read_bus_word(&m, 0xd1000214u), 0xa0000000u);
    CHECK_EQ(read_bus_word(&m, 0x11000214u), UINT32_MAX);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, 0xd1000144u, 4, 0x12345678u), 0);
    CHECK_EQ(read_bus_word(&m, 0xd1000144u), 0x12345678u);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, 0xd1400000u, 4, 0x20403c7eu), 0);
    CHECK_EQ(m.cpu.bus.write(m.cpu.bus.user, 0xd1800000u, 4, 0x01234567u), 0);
    const uint8_t texel_bytes[] = { 0x01, 0x23, 0x45, 0x67 };
    machine_reset(&m);
    CHECK_EQ(read_bus_word(&m, 0xd1000144u), 0);
    CHECK_EQ(read_bus_word(&m, 0xd1400000u), 0x20403c7eu);
    CHECK_EQ(read_bus_word(&m, 0xd1800000u), UINT32_MAX);
    CHECK(memcmp(m.voodoo.texture_ram[0], texel_bytes, sizeof(texel_bytes)) == 0);
    CHECK_EQ(machine_build_boot_params(&m, MACH_BOOT_SCSI, 0), 0);
    CHECK_EQ(m.pci_table_funcs, 5);
    machine_free(&m);
}

static void test_indexed_device_configuration(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CHECK(0); return; }
    CHECK_EQ(machine_pci_boot_init(&m), 0);
    const ppc_bus bus = m.cpu.bus;
    CHECK_EQ(m.vga.bar0, 0x10000000u);
    CHECK_EQ(m.vga.pci_cmd, 3);
    CHECK_EQ(bus.write(bus.user, 0x80000cf8u, 4, 0x04680080u), 0);
    CHECK_EQ(read_bus_word(&m, 0x80000cfcu), 0x03000000u);
    m.vga.sr[7] = 1;
    CHECK_EQ(bus.write(bus.user, 0xd0000100u, 4, 0x12345678u), 0);
    CHECK_EQ(read_bus_word(&m, 0xd0000100u), 0x12345678u);
    CHECK_EQ(m.vga.vram[0x100], 0x12);

    CHECK_EQ(bus.write(bus.user, 0x80000cf8u, 4, 0x04680080u), 0);
    CHECK_EQ(bus.write(bus.user, 0x80000cfcu, 4, 0x0300ffffu), 0);
    CHECK_EQ(m.vga.pci_cmd, 3);
    CHECK_EQ(read_bus_word(&m, 0x80000cfcu), 0x03000000u);
    CHECK_EQ(bus.write(bus.user, 0x80000cfcu, 2, 0), 0);
    CHECK_EQ(m.vga.pci_cmd, 0);
    CHECK_EQ(read_bus_word(&m, 0xd0000100u), UINT32_MAX);

    CHECK_EQ(bus.write(bus.user, 0x80000cf8u, 4, 0x10600080u), 0);
    CHECK_EQ(bus.write(bus.user, 0x80000cfcu, 4, 0x01e00000u), 0);
    CHECK_EQ(scsi_win_base(&m.scsi), 0xe000u);
    CHECK_EQ(read_bus_word(&m, 0x80000cfcu), 0x01e00000u);
    machine_free(&m);
}

int main(void)
{
    test_basic();
    test_width_and_protect();
    test_orig_mpc105_table();
    test_names();
    test_identity_table();
    test_boot_init();
    test_devnum();
    test_boot_sequence();
    test_voodoo_pci();
    test_indexed_device_configuration();
    printf("test_pcilog: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
