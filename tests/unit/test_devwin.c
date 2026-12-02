/*
 * The kernel registers device windows as type-4 descriptors and scans their
 * allocation bitmaps. Unmapped reads made bit 6 (allocated) appear set everywhere,
 * sending the allocator into an endless list walk at 0x57af0.
 */
#include "core/machine.h"
#include <stdio.h>
#include <string.h>

static int checks, failures;

#define CK(c)                                                   \
    do {                                                        \
        checks++;                                               \
        if (!(c)) {                                             \
            failures++;                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n",                 \
                    __FILE__, __LINE__, #c);                    \
        }                                                       \
    } while (0)

/* Read through the CPU bus callback to exercise the guest access path. */
static uint32_t rd8(machine *m, uint32_t ea)
{
    uint32_t v = 0;
    m->cpu.bus.read(m->cpu.bus.user, ea, 1, &v);
    return v & 0xff;
}

static void wr8(machine *m, uint32_t ea, uint8_t val)
{
    m->cpu.bus.write(m->cpu.bus.user, ea, 1, val);
}

/* An empty allocation bitmap reads zero. Bit 6 is the allocated flag. */
static void test_windows_readable(void)
{
    machine m;
    machine_init(&m, 32, NULL, 0);

    const uint32_t bases[] = {
        0x08000000u, 0x10000000u, 0x12000000u, 0x12040000u,
        0x12041000u, 0x12051000u, 0x12151000u, 0x12152000u,
    };
    for (unsigned i = 0; i < sizeof(bases) / sizeof(bases[0]); i++) {
        const uint32_t v = rd8(&m, bases[i]);
        CK(v == 0x00);
        CK(((v >> 6) & 1) == 0);
    }

    machine_free(&m);
}

/*
 * The kernel's observed scan address 0x12035880 must fall inside the window at
 * 0x12000000.
 */
static void test_measured_scan_addr(void)
{
    machine m;
    machine_init(&m, 32, NULL, 0);

    const uint32_t v = rd8(&m, 0x12035880u);
    CK(v == 0x00);
    CK(((v >> 6) & 1) == 0);

    machine_free(&m);
}

/* Allocation marks must survive until the next scan. */
static void test_write_persists(void)
{
    machine m;
    machine_init(&m, 32, NULL, 0);

    const uint32_t ea = 0x12035880u;
    CK(rd8(&m, ea) == 0x00);

    wr8(&m, ea, 0x80);
    CK(rd8(&m, ea) == 0x80);

    wr8(&m, ea, 0x00);
    CK(rd8(&m, ea) == 0x00);

    machine_free(&m);
}


/*
 * On exception return (0x54ae8), the kernel sets r1 to 0xfc008c90 and reloads LR
 * from r1+8 at 0x54b94. An unmapped read makes bclr jump to 0xfffffffc. The
 * original accepts writes to this stack window.
 */
static void test_fc_window(void)
{
    machine m;
    machine_init(&m, 32, NULL, 0);

    CK(rd8(&m, 0xfc008c90u) != 0xff);
    CK(rd8(&m, 0xfc008d80u) != 0xff);
    CK(rd8(&m, 0xfc009000u) != 0xff);

    wr8(&m, 0xfc008d88u, 0x98);
    CK(rd8(&m, 0xfc008d88u) == 0x98);

    machine_free(&m);
}

/* Device window backing must leave RAM accesses intact. */
static void test_ram_not_shadowed(void)
{
    machine m;
    machine_init(&m, 32, NULL, 0);

    machine *mm = &m;
    CK(mm->cpu.bus.write(mm->cpu.bus.user, 0x00100000u, 4, 0xdeadbeef) == 0);
    uint32_t v = 0;
    mm->cpu.bus.read(mm->cpu.bus.user, 0x00100000u, 4, &v);
    CK(v == 0xdeadbeefu);

    machine_free(&m);
}

int main(void)
{
    test_windows_readable();
    test_measured_scan_addr();
    test_write_persists();
    test_fc_window();
    test_ram_not_shadowed();

    if (failures) {
        fprintf(stderr, "test_devwin: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_devwin: all %d checks passed\n", checks);
    return 0;
}
