/*
 * The kernel's load_module reads the previous container pointer at container + 0x28
 * + sectionCount * 28 and passes it to the recursive call. Original -dumpat
 * snapshots show [0xf707c] = 0x000c7000 (BFS to kernel) and [0xc707c] = 0 (end of
 * list). A zero BFS slot causes load_module(NULL) and a "kernel binary
 * inconsistent" panic.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/machine.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static uint32_t rd32(machine *m, uint32_t ea)
{
    uint32_t v = 0;
    if (m->cpu.bus.read(m->cpu.bus.user, ea, 4, &v) != 0) return 0xffffffffu;
    return v;
}

static size_t make_pef(uint8_t *b, size_t cap, const uint8_t *kinds, int n)
{
    memset(b, 0, cap);
    memcpy(b, "Joy!peffpwpc", 12);
    b[0x0f] = 1;                       /* formatVersion */
    b[0x21] = (uint8_t)n;              /* sectionCount (u16 BE) */
    for (int i = 0; i < n; i++) {
        const size_t s = 0x28u + (size_t)i * 28u;
        b[s + 0] = 0xff;               /* sentinel */
        b[s + 1] = 0xff;
        b[s + 2] = 0xff;
        b[s + 3] = 0xff;
        b[s + 0x0c] = 0x00;
        b[s + 0x0d] = 0x00;
        b[s + 0x0e] = 0x00;
        b[s + 0x0f] = 0x10;
        b[s + 0x10] = 0x00;            /* packedSize */
        b[s + 0x11] = 0x00;
        b[s + 0x12] = 0x00;
        b[s + 0x13] = 0x10;
        b[s + 0x14] = 0x00;            /* containerOffset => 0x100 + i*0x20 */
        b[s + 0x15] = 0x00;
        b[s + 0x16] = 0x00;
        b[s + 0x17] = (uint8_t)(0x80 + i * 0x20);
        b[s + 0x18] = kinds[i];        /* kind */
    }
    return cap;
}

int main(void)
{
    machine m;
    uint8_t pef[0x400];
    const uint8_t kinds[3] = { 0, 2, 4 };

    if (machine_init(&m, 32, NULL, 0) != 0) { printf("init fail\n"); return 1; }

    CHECK(rd32(&m, 0xf707cu) == 0);

    make_pef(pef, sizeof pef, kinds, 3);
    CHECK(machine_load_bfs_module(&m, pef, sizeof pef) == 0);

    CHECK(rd32(&m, 0xf707cu) == MACH_PEF_RESIDENT_KERNEL);
    /* The kernel container already terminates the list at the same offset. */
    CHECK(rd32(&m, 0xc707cu) == 0);

    /* With two sections the slot moves to offset 0x60. */
    machine_free(&m);
    if (machine_init(&m, 32, NULL, 0) != 0) return 1;
    make_pef(pef, sizeof pef, kinds, 2);
    CHECK(machine_load_bfs_module(&m, pef, sizeof pef) == 0);
    CHECK(rd32(&m, 0xf7060u) == MACH_PEF_RESIDENT_KERNEL);
    CHECK(rd32(&m, 0xf707cu) == 0);

    machine_free(&m);
    printf("test_bfs_modslot: %s (%d failures)\n",
           g_fail ? "FAILED" : "all checks passed", g_fail);
    return g_fail ? 1 : 0;
}
