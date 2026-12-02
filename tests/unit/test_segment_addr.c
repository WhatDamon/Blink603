/*
 * The kernel copies the resident PEF section table into region descriptors. A zero
 * load-address slot registers the wrong physical range and causes vm_list_remove to
 * panic with 'not in list'. Original snapshots show code at 0x3100, data at
 * 0x80000, and loader at 0xc7090.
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
    bebus_read(&m->bus, ea, 4, &v);
    return v;
}

/* Use a synthetic PEF with 28-byte section descriptors. */
static size_t make_pef(uint8_t *buf, size_t cap,
                       const uint8_t *kinds, unsigned nsec)
{
    memset(buf, 0, cap);
    memcpy(buf, "Joy!peffpwpc", 12);
    put32(buf + 0x0c, 1);                     /* version */
    buf[0x20] = (uint8_t)(nsec >> 8);         /* sectionCount u16 BE */
    buf[0x21] = (uint8_t)nsec;

    for (unsigned s = 0; s < nsec; s++) {
        uint8_t *sec = buf + 0x28 + s * 28;
        put32(sec, 0xffffffffu);              /* sentinel */
        put32(sec + 4, 0);
        put32(sec + 8, 0x1000 + s * 0x100);
        sec[0x18] = kinds[s];                 /* kind */
    }
    return cap;
}

static void test_fill_three_segments(void)
{
    enum { CAP = 0x1000 };
    uint8_t *pef = calloc(1, CAP);
    const uint8_t kinds[3] = { 0, 2, 4 };     /* code / paged data / loader */
    make_pef(pef, CAP, kinds, 3);

    machine m;
    memset(&m, 0, sizeof m);
    machine_init(&m, 32, NULL, 0);
    CK(machine_load_kernel_resident(&m, pef, CAP) == 0);

    const uint32_t base = MACH_PEF_RESIDENT_KERNEL;
    CK(rd32(&m, base + 0x28 + 4) == MACH_PEF_CODE_ADDR);
    CK(rd32(&m, base + 0x28 + 28 + 4) == MACH_PEF_DATA_ADDR);
    CK(rd32(&m, base + 0x28 + 56 + 4) == MACH_PEF_LOADER_ADDR);

    CK(MACH_PEF_CODE_ADDR == 0x00003100u);
    CK(MACH_PEF_DATA_ADDR == 0x00080000u);
    CK(MACH_PEF_LOADER_ADDR == 0x000c7090u);

    /* Preserve the descriptor sentinel and totalSize when filling the load address. */
    CK(rd32(&m, base + 0x28) == 0xffffffffu);
    CK(rd32(&m, base + 0x28 + 8) == 0x00001000u);


    machine_free(&m);
    free(pef);
}

static void test_unknown_kind_untouched(void)
{
    enum { CAP = 0x1000 };
    uint8_t *pef = calloc(1, CAP);
    const uint8_t kinds[2] = { 7, 0 };
    make_pef(pef, CAP, kinds, 2);

    machine m;
    memset(&m, 0, sizeof m);
    machine_init(&m, 32, NULL, 0);
    CK(machine_load_kernel_resident(&m, pef, CAP) == 0);

    const uint32_t base = MACH_PEF_RESIDENT_KERNEL;
    CK(rd32(&m, base + 0x28 + 4) == 0);
    CK(rd32(&m, base + 0x28 + 28 + 4) == MACH_PEF_CODE_ADDR);

    machine_free(&m);
    free(pef);
}

/* A named section keeps its name offset and receives its load address. */
static void test_named_section(void)
{
    enum { CAP = 0x1000 };
    uint8_t *pef = calloc(1, CAP);
    const uint8_t kinds[1] = { 0 };
    make_pef(pef, CAP, kinds, 1);
    put32(pef + 0x28, 0x12345678u);           /* name offset */

    machine m;
    memset(&m, 0, sizeof m);
    machine_init(&m, 32, NULL, 0);
    CK(machine_load_kernel_resident(&m, pef, CAP) == 0);
    CK(rd32(&m, MACH_PEF_RESIDENT_KERNEL + 0x28) == 0x12345678u);
    CK(rd32(&m, MACH_PEF_RESIDENT_KERNEL + 0x28 + 4) == MACH_PEF_CODE_ADDR);

    machine_free(&m);
    free(pef);
}

/*
 * The original copies all 8626 loader bytes from file offset 0x80 to 0xc7090.
 * Reproduce the rule with a synthetic section.
 */
static void test_loader_segment_copied(void)
{
    enum { CAP = 0x1000, COFF = 0x100, PACKED = 0x40 };
    uint8_t *pef = calloc(1, CAP);
    const uint8_t kinds[1] = { 4 };
    make_pef(pef, CAP, kinds, 1);

    /* In each descriptor, packedSize is at +0x10 and containerOffset is at +0x14. */
    put32(pef + 0x28 + 0x10, PACKED);
    put32(pef + 0x28 + 0x14, COFF);

    memset(pef + 0x70, 0xce, 0x20);  /* host-file padding and payload */
    pef[0x300] = 0xcf;

    for (int i = 0; i < PACKED; i++)
        pef[COFF + i] = (uint8_t)(0xA0 + i);

    machine m;
    memset(&m, 0, sizeof m);
    machine_init(&m, 32, NULL, 0);

    for (uint32_t i = 0; i < PACKED; i++)
        bebus_write(&m.bus, MACH_PEF_LOADER_ADDR + i, 1, 0);

    CK(machine_load_kernel_resident(&m, pef, CAP) == 0);

    int ok = 1;
    for (int i = 0; i < PACKED; i++) {
        uint32_t b = 0;
        bebus_read(&m.bus, MACH_PEF_LOADER_ADDR + (uint32_t)i, 1, &b);
        if (b != (uint32_t)(uint8_t)(0xA0 + i)) ok = 0;
    }
    CK(ok);

    uint32_t beyond = 0;
    bebus_read(&m.bus, MACH_PEF_LOADER_ADDR + PACKED, 1, &beyond);
    CK(beyond == 0);
    CK(rd32(&m, MACH_PEF_RESIDENT_KERNEL + 0x80) == 0);
    CK(rd32(&m, MACH_PEF_RESIDENT_KERNEL + COFF) == 0);
    CK(rd32(&m, MACH_PEF_RESIDENT_KERNEL + 0x300) == 0);

    machine_free(&m);
    free(pef);
}

/*
 * Copy the BFS code and data before the loader. The loader destination at 0xf7090
 * overlaps the container and would overwrite source code bytes before they reach
 * 0xca000.
 */
static void test_bfs_module_segments(void)
{
    enum { CAP = 0x1200, CODE_OFF = 0x300, CODE_LEN = 0x20,
           DATA_OFF = 0x340, DATA_LEN = 0x10, LOADER_OFF = 0x80, LOADER_LEN = 0x40 };
    uint8_t *pef = calloc(1, CAP);
    const uint8_t kinds[3] = { 0, 2, 4 };
    make_pef(pef, CAP, kinds, 3);

    put32(pef + 0x28 + 0x0c, CODE_LEN);        /* unpackedSize */
    put32(pef + 0x28 + 0x10, CODE_LEN);        /* packedSize   */
    put32(pef + 0x28 + 0x14, CODE_OFF);        /* containerOffset */
    put32(pef + 0x28 + 28 + 0x0c, DATA_LEN);
    put32(pef + 0x28 + 28 + 0x10, DATA_LEN);
    put32(pef + 0x28 + 28 + 0x14, DATA_OFF);
    /* sec2: loader */
    put32(pef + 0x28 + 56 + 0x0c, LOADER_LEN);
    put32(pef + 0x28 + 56 + 0x10, LOADER_LEN);
    put32(pef + 0x28 + 56 + 0x14, LOADER_OFF);

    for (int i = 0; i < CODE_LEN; i++)
        pef[CODE_OFF + i] = (uint8_t)(0x10 + i);
    for (int i = 0; i < DATA_LEN; i++)
        pef[DATA_OFF + i] = (uint8_t)(0x40 + i);
    for (int i = 0; i < LOADER_LEN; i++)
        pef[LOADER_OFF + i] = (uint8_t)(0x80 + i);

    machine m;
    memset(&m, 0, sizeof m);
    machine_init(&m, 32, NULL, 0);

    CK(machine_load_bfs_module(&m, pef, CAP) == 0);

    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + LOADER_OFF) == 0);
    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + CODE_OFF) == 0);
    CK(rd32(&m, MACH_PEF_RESIDENT_BFS + DATA_OFF) == 0);

    int okc = 1, okd = 1;
    for (int i = 0; i < CODE_LEN; i++) {
        uint32_t b = 0;
        bebus_read(&m.bus, MACH_PEF_BFS_CODE_ADDR + (uint32_t)i, 1, &b);
        if (b != (uint32_t)(uint8_t)(0x10 + i)) okc = 0;
    }
    CK(okc);
    for (int i = 0; i < DATA_LEN; i++) {
        uint32_t b = 0;
        bebus_read(&m.bus, MACH_PEF_BFS_DATA_ADDR + (uint32_t)i, 1, &b);
        if (b != (uint32_t)(uint8_t)(0x40 + i)) okd = 0;
    }
    CK(okd);

    uint32_t j = 0;
    bebus_read(&m.bus, MACH_PEF_RESIDENT_BFS, 4, &j);
    CK(j == 0x4a6f7921u);

    machine_free(&m);
    free(pef);
}

static void test_rejects_bad_args(void)
{
    machine m;
    memset(&m, 0, sizeof m);
    machine_init(&m, 32, NULL, 0);

    uint8_t dummy[16] = { 0 };
    CK(machine_load_kernel_resident(NULL, dummy, sizeof dummy) == -1);
    CK(machine_load_kernel_resident(&m, NULL, 16) == -1);
    CK(machine_load_kernel_resident(&m, dummy, 0) == -1);

    machine_free(&m);
}

int main(void)
{
    test_fill_three_segments();
    test_unknown_kind_untouched();
    test_named_section();
    test_loader_segment_copied();
    test_bfs_module_segments();
    test_rejects_bad_args();

    if (fails) {
        printf("test_segment_addr: %d check(s) failed\n", fails);
        return 1;
    }
    printf("test_segment_addr: all checks passed (0 failures)\n");
    return 0;
}
