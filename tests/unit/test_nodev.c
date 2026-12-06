/*
 * BEBOX_NODEV disables I/O port claims for selected devices. Test mask parsing and
 * port ownership without booting a guest.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/machine.h"

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

static machine m;

typedef struct {
    const char *env;
    uint32_t    bit;
    uint16_t    port;
} probe;

static const probe probes[] = {
    { "fdc",    MACH_DEV_FDC,    0x3f4u },
    { "rtc",    MACH_DEV_RTC,    0x71u  },
    { "kbc",    MACH_DEV_KBC,    0x60u  },
    { "uart",   MACH_DEV_UART,   0x3f8u },
    { "dma",    MACH_DEV_DMA,    0x08u  },
    { "pic",    MACH_DEV_PIC,    0x20u  },
    { "pit",    MACH_DEV_PIT,    0x43u  },
    { "vga",    MACH_DEV_VGA,    0x3d4u },
    { "ide",    MACH_DEV_IDE,    0x1f7u },
    { "scsi",   MACH_DEV_SCSI,   0xf006u },
    { "cs4231", MACH_DEV_CS4231, 0x830u },
    { "ne2000", MACH_DEV_NE2000, 0xe0u  },
};

#define NPROBE (sizeof(probes) / sizeof(probes[0]))

/* Install the adapter and program its PCI I/O window as the guest would. */
static int init_all(machine *mm)
{
    if (machine_init(mm, 16, NULL, 0) != 0) return -1;
    if (machine_enable_net(mm) != 0) {
        machine_free(mm);
        return -1;
    }
    ppc_bus *cpu = &mm->cpu.bus;
    cpu->write(cpu->user, MACH_IO_BASE + 0xcf8, 4, 0x10780080u);
    cpu->write(cpu->user, MACH_IO_BASE + 0xcfc, 4, 0xe1000000u);
    cpu->write(cpu->user, MACH_IO_BASE + 0xcf8, 4, 0x04780080u);
    cpu->write(cpu->user, MACH_IO_BASE + 0xcfc, 4, 0x01000000u);
    return 0;
}

static int claims(machine *mm, uint16_t port)
{
    uint8_t v = 0;
    return machine_io_read(mm, port, &v, 0);
}

static void test_all_enabled(void)
{
    unsetenv("BEBOX_NODEV");
    if (init_all(&m) != 0) { CHECK(0); return; }
    CHECK(m.dev_disable == 0u);
    for (size_t i = 0; i < NPROBE; i++) {
        if (probes[i].port == 0xf006u) continue;  /* The SCSI window needs PCI BAR0 setup. */
        if (!claims(&m, probes[i].port)) {
            printf("FAIL device %s did not claim port %03x\n",
                   probes[i].env, probes[i].port);
            failures++;
        }
    }
    machine_free(&m);
}

static void test_one_disabled(size_t idx)
{
    char buf[64];
    snprintf(buf, sizeof buf, "%s", probes[idx].env);
    setenv("BEBOX_NODEV", buf, 1);

    if (init_all(&m) != 0) { CHECK(0); return; }
    CHECK(m.dev_disable == probes[idx].bit);

    if (claims(&m, probes[idx].port)) {
        printf("FAIL disabling %s left port %03x claimed\n",
               probes[idx].env, probes[idx].port);
        failures++;
    }

    /* Use a different device's port as a control. */
    for (size_t j = 0; j < NPROBE; j++) {
        if (j == idx) continue;
        if (probes[j].bit == probes[idx].bit) continue;
        if (probes[j].port == 0xf006u) continue;             /* Skip the SCSI window until PCI BAR0 is configured. */
        if (probes[j].port == 0x60u && probes[idx].bit == MACH_DEV_UART) continue;
        if (probes[j].port == 0x3f4u && probes[idx].bit == MACH_DEV_UART) continue;
        if (probes[j].port == 0x3f8u && probes[idx].bit == MACH_DEV_FDC) continue;
        if (!claims(&m, probes[j].port)) {
            printf("FAIL disabling %s also disabled %s port %03x\n",
                   probes[idx].env, probes[j].env, probes[j].port);
            failures++;
        }
        break;
    }
    machine_free(&m);
}

/* Names may be comma- or space-separated. Accept aliases and ignore unknown names. */
static void test_parse(void)
{
    setenv("BEBOX_NODEV", "rtc, fdc", 1);
    if (init_all(&m) != 0) { CHECK(0); return; }
    CHECK(m.dev_disable == (MACH_DEV_RTC | MACH_DEV_FDC));
    machine_free(&m);

    setenv("BEBOX_NODEV", "serial audio", 1);
    if (init_all(&m) != 0) { CHECK(0); return; }
    CHECK(m.dev_disable == (MACH_DEV_UART | MACH_DEV_CS4231));
    machine_free(&m);

    setenv("BEBOX_NODEV", "nosuchthing", 1);
    if (init_all(&m) != 0) { CHECK(0); return; }
    CHECK(m.dev_disable == 0u);
    machine_free(&m);

    setenv("BEBOX_NODEV", "", 1);
    if (machine_init(&m, 16, NULL, 0) != 0) { CHECK(0); return; }
    CHECK(m.dev_disable == 0u);
    machine_free(&m);

    unsetenv("BEBOX_NODEV");
    if (init_all(&m) != 0) { CHECK(0); return; }
    CHECK(m.dev_disable == 0u);
    machine_free(&m);
}

int main(void)
{
    test_all_enabled();
    for (size_t i = 0; i < NPROBE; i++) test_one_disabled(i);
    test_parse();

    if (failures) {
        printf("test_nodev: %d failures\n", failures);
        return 1;
    }
    printf("test_nodev: all checks passed (0 failures)\n");
    return 0;
}
