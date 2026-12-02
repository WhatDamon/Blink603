/*
 * Boot parameter expectations come from original -dumpat 5ae00 and kernel-entry
 * snapshots.
 */
#include "core/machine.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CK(c) do{ if(!(c)){ printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); fails++; } }while(0)

static uint32_t rd32(machine *m, uint32_t ea)
{
    uint32_t v = 0;
    m->cpu.bus.read(m->cpu.bus.user, ea, 4, &v);
    return v;
}

static void rname(machine *m, uint32_t ea, char *out, size_t cap)
{
    size_t i = 0;
    for (; i + 1 < cap; i++) {
        uint32_t c = 0;
        m->cpu.bus.read(m->cpu.bus.user, ea + (uint32_t)i, 1, &c);
        if (!c) break;
        out[i] = (char)c;
    }
    out[i] = 0;
}

static void test_ram_header(void)
{
    /* Win32 snapshots at the kernel entry, for every supported RAM size. */
    static const uint32_t masks[] = {
        1, 1, 3, 3, 7, 7, 15, 15, 31, 31, 63, 63, 127, 127, 255, 255,
    };
    for (unsigned i = 0; i < sizeof masks / sizeof masks[0]; i++) {
        const unsigned ram_mb = (i + 1) * 16;
        const uint32_t base = i == 0 ? 0x00880000u : 0x01180000u;
        machine m;
        if (machine_init(&m, ram_mb, NULL, 0) != 0) { CK(0); return; }
        CK(machine_build_boot_params(&m, MACH_BOOT_SCSI, 0) == 0);
        CK(rd32(&m, MACH_BOOT_HDR_BASE) == ((uint32_t)ram_mb << 20));
        CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x0c) == base + 0x70);
        CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x10) == 0);
        CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x14) == base + 0x18);
        CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x18) == masks[i]);
        CK(rd32(&m, base + 0xc0) == ((uint32_t)ram_mb << 20));
        machine_free(&m);
    }
}

static void test_boot_device(void)
{
    static const struct {
        machine_boot_bus bus;
        unsigned unit;
        const char *volume, *short_path, *long_path;
    } cases[] = {
        { MACH_BOOT_SCSI, 2, "/scsi_0_2_0_0_0",
          "/dev/disk/scsi/020/raw", "/dev/disk/scsi/0/2/0/raw" },
        { MACH_BOOT_IDE, 0, "/ide_0_master_0_0_0",
          "/dev/disk/ide/0/master/raw", "/dev/disk/ide/ata/0/master/0/raw" },
        { MACH_BOOT_IDE, 1, "/ide_0_slave_0_0_0",
          "/dev/disk/ide/0/slave/raw", "/dev/disk/ide/ata/0/slave/0/raw" },
    };
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { CK(0); return; }
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const uint32_t base = MACH_BOOT_KV_BASE;
        char path[48];
        CK(machine_build_boot_params(&m, cases[i].bus, cases[i].unit) == 0);
        rname(&m, base + 0x28, path, sizeof path);
        CK(strcmp(path, cases[i].volume) == 0);
        CK(rd32(&m, base + 0x158) == strlen(cases[i].short_path) + 1);
        CK(rd32(&m, base + 0x428) == strlen(cases[i].long_path) + 1);
        const uint32_t short_data = rd32(&m, base + 0x15c);
        const uint32_t config_ptr = rd32(&m, rd32(&m, base + 0x1cc));
        CK(short_data == base + 0x180);
        CK(config_ptr == base + 0x1a0);
        rname(&m, short_data, path, sizeof path);
        CK(strcmp(path, cases[i].short_path) == 0);
        rname(&m, config_ptr, path, sizeof path);
        CK(strcmp(path, cases[i].short_path) == 0);
        rname(&m, rd32(&m, base + 0x42c), path, sizeof path);
        CK(strcmp(path, cases[i].long_path) == 0);
    }
    CK(machine_build_boot_params(&m, MACH_BOOT_SCSI, 7) == -1);
    CK(machine_build_boot_params(&m, MACH_BOOT_IDE, 2) == -1);

    static const uint8_t image[4096] = {0};
    CK(bebox_disk_open_memory(&m.ide_media[1], "test", image, sizeof image) == 0);
    ide_attach(&m.ide[1], &m.ide_media[1]);
    CK(machine_build_boot_params(&m, MACH_BOOT_IDE, 1) == 0);
    uint32_t ide_record = 0;
    for (uint32_t node = rd32(&m, MACH_BOOT_HDR_BASE + 0x0c); node; node = rd32(&m, node)) {
        char name[40];
        rname(&m, rd32(&m, node + 4), name, sizeof name);
        if (strcmp(name, "ide_devices") != 0) continue;
        CK(rd32(&m, node + 8) == 176);
        ide_record = rd32(&m, node + 12);
        break;
    }
    CK(ide_record != 0);
    if (ide_record) {
        CK(rd32(&m, ide_record) == 0);
        const uint32_t slave = ide_record + 44;
        CK(rd32(&m, slave) == 8);
        CK(rd32(&m, slave + 4) == 0x00010000u);
        CK(rd32(&m, slave + 8) == 0x0010003fu);
        CK(rd32(&m, slave + 12) == 0x03f00200u);
        CK(rd32(&m, slave + 16) == 1);
        CK(rd32(&m, slave + 32) == 1);
    }
    machine_free(&m);
}

int main(void)
{
    test_ram_header();
    test_boot_device();
    machine m;
    machine_init(&m, 32, NULL, 0);
    CK(machine_build_boot_params(&m, MACH_BOOT_SCSI, 0) == 0);

    CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x00) == 0x02000000u);
    CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x04) == 0xfeedbabeu);
    CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x08) == 0x000845e8u);
    CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x10) == 0);   /* Filled by the guest */
    /*
     * The heap starts at 0xf8000 in the original snapshots. Starting it at 0xf7000
     * lets malloc zero the resident BFS PEF and causes a "kernel binary
     * inconsistent" panic.
     */
    CK(rd32(&m, MACH_BOOT_HDR_BASE + 0x1c) == MACH_PEF_RESIDENT_BFS + 0x1000u);

    /* The routine at 0x4ed60 needs a nonzero template pointer to build the list. */
    const uint32_t chain = rd32(&m, MACH_BOOT_HDR_BASE + 0x0c);
    CK(chain != 0);
    CK(chain == MACH_BOOT_KV_BASE + 0x70u);

    static const char *want[21] = {
        "driversettings", "memsize", "boot_kernel_name", "boot_config_dev_2",
        "boot_kernel_dev_2", "boot_config_dev", "boot_kernel_dev",
        "ide_devices", "boot_kernel_partition_id", "boot_kernel_session_id",
        "boot_kernel_logical_block_size", "boot_kernel_size",
        "boot_kernel_off", "boot_kernel_dev_3", "boot_kernel_fs",
        "boot_kernel_name_2", "debug_output", "fs_ld_info",
        "kernel_ld_info", "pci_table_v5", "pci_busses",
    };

    uint32_t n = chain;
    int count = 0;
    while (n && count < 32) {
        char nm[64];
        rname(&m, rd32(&m, n + 4), nm, sizeof nm);
        if (count < 21) {
            if (strcmp(nm, want[count]) != 0)
                printf("  key #%d: got '%s' want '%s'\n", count, nm, want[count]);
            CK(strcmp(nm, want[count]) == 0);
        }
        /* Each node stores its name at +0x10 and aligns its data to 16 bytes. */
        CK(rd32(&m, n + 4) == n + 0x10u);
        CK((rd32(&m, n + 12) & 0xfu) == 0);
        n = rd32(&m, n + 0);
        count++;
    }
    CK(count == 21);
    CK(n == 0);

    n = chain;
    while (n) {
        char nm[64];
        rname(&m, rd32(&m, n + 4), nm, sizeof nm);
        const uint32_t dp = rd32(&m, n + 12), sz = rd32(&m, n + 8);
        if (strcmp(nm, "memsize") == 0) {
            CK(sz == 4);
            CK(rd32(&m, dp) == 32u * 1024u * 1024u);
        } else if (strcmp(nm, "kernel_ld_info") == 0) {
            CK(rd32(&m, dp) == MACH_PEF_RESIDENT_KERNEL);
        } else if (strcmp(nm, "fs_ld_info") == 0) {
            CK(rd32(&m, dp) == MACH_PEF_RESIDENT_BFS);
        } else if (strcmp(nm, "pci_table_v5") == 0) {
            CK(sz == 480);
            CK(rd32(&m, dp) == 0x10570001u);      /* mpc105 1057:0001 */
        } else if (strcmp(nm, "pci_busses") == 0) {
            CK(sz == 16);
            CK(rd32(&m, dp) == 0x80000000u);
        } else if (strcmp(nm, "boot_kernel_logical_block_size") == 0) {
            CK(rd32(&m, dp) == 0x200u);
        }
        n = rd32(&m, n + 0);
    }

    machine_free(&m);

    CK(machine_build_boot_params(NULL, MACH_BOOT_SCSI, 0) == -1);

    printf("test_bootparams: %s (%d failures)\n",
           fails ? "FAILED" : "all checks passed", fails);
    return fails ? 1 : 0;
}
