/*
 * The original -dumpat 5ae00 snapshot contains the full BFS PEF at 0xf7000. Its
 * section fields match the 181905-byte beos/system/add-ons/kernel/file_systems/bfs
 * file.
 */
#include "core/machine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CK(c) do{ if(!(c)){ printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); fails++; } }while(0)

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t rd32(machine *m, uint32_t ea)
{
    uint32_t v = 0;
    m->cpu.bus.read(m->cpu.bus.user, ea, 4, &v);
    return v;
}

int main(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) return 1;

    /* The synthetic PEF matches the real module's header and section table layout. */
    static uint8_t pef[0x26000];
    memset(pef, 0, sizeof pef);
    memcpy(pef, "Joy!peffpwpc", 12);
    pef[0x0c] = 0; pef[0x0d] = 0; pef[0x0e] = 0; pef[0x0f] = 1;  /* version 1 */
    pef[0x20] = 0; pef[0x21] = 3;    /* sectionCount = 3 */
    pef[0x22] = 0; pef[0x23] = 2;    /* instSectionCount = 2 */
    /* sec0: kind 0, total/unpack/packed = 152600, off = 1552 */
    {
        uint8_t *o = pef + 0x30;
        const uint32_t tot = 152600, off = 1552;
        put32(o + 0, tot);
        put32(o + 4, tot);
        put32(o + 8, tot);
        put32(o + 12, off);
        o[16]=0;                          /* kind = code */
    }

    CK(machine_load_bfs_module(&m, pef, sizeof pef) == 0);
    CK(MACH_PEF_RESIDENT_BFS == 0x000f7000u);

    CK(rd32(&m, MACH_PEF_RESIDENT_BFS) == 0x4a6f7921u);       /* 'Joy!' */
    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + 4) == 0x70656666u);   /* 'peff' */
    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + 8) == 0x70777063u);   /* 'pwpc' */
    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + 0x0c) == 1u);         /* version */
    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + 0x20) == 0x00030002u);

    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + 0x30) == 152600u);
    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + 0x3c) == 1552u);

    CK(machine_load_bfs_module(NULL, pef, sizeof pef) == -1);
    CK(machine_load_bfs_module(&m, NULL, 100) == -1);
    CK(machine_load_bfs_module(&m, pef, 0) == -1);

    CK(machine_load_bfs_module(&m, pef, 32u * 1024u * 1024u) == -1);

    /* The resident copy must preserve the loaded kernel code at 0x3100. */
    CK(rd32(&m, 0x3100) != 0x4a6f7921u);

    machine_free(&m);
    printf("test_bfs_module: %s (%d failures)\n",
           fails ? "FAILED" : "all checks passed", fails);
    return fails ? 1 : 0;
}
