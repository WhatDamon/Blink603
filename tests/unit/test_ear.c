/*
 * Original traces at 0x55100 show the kernel reading EAR and masking the low nibble
 * for the CPU index: 0 on CPU 0 and 1 on CPU 1.
 */
#include "cpu/ppc.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static int failures = 0, checks = 0;
#define CHECK_EQ(g, w) do { checks++; long long _g=(long long)(g),_w=(long long)(w); \
    if (_g != _w) { failures++; printf("FAIL %s:%d  got %lld want %lld\n", \
    __FILE__, __LINE__, _g, _w); } } while (0)

static uint8_t mem[65536];
static int fr(void *u, uint32_t ea, unsigned sz, uint32_t *o)
{ (void)u; if (ea+sz > sizeof mem) return -1;
  uint32_t v=0; for (unsigned i=0;i<sz;i++) v=(v<<8)|mem[ea+i]; *o=v; return 0; }
static int fw(void *u, uint32_t ea, unsigned sz, uint32_t val)
{
    (void)u;
    if (ea + sz > sizeof mem) return -1;
    for (unsigned i = 0; i < sz; i++)
        mem[ea + sz - 1 - i] = (uint8_t)(val >> (8 * i));
    return 0;
}

static void setup(ppc_state *s, ppc_bus *b)
{
    memset(&mem, 0, sizeof mem);
    ppc_reset(s);
    memset(b, 0, sizeof *b);
    b->read = fr; b->write = fw;
    s->bus = *b;
    s->msr = PPC_MSR_EE;
    s->pc = 0;
}

#define MFSPR(rd,spr) (0x7c0002a6u | ((uint32_t)(rd)<<21) \
    | (((uint32_t)(spr)&0x1f)<<16) | ((((uint32_t)(spr)>>5)&0x1f)<<11))
#define MTSPR(rs,spr) (0x7c0003a6u | ((uint32_t)(rs)<<21) \
    | (((uint32_t)(spr)&0x1f)<<16) | ((((uint32_t)(spr)>>5)&0x1f)<<11))

int main(void)
{
    ppc_state s; ppc_bus b;

    setup(&s, &b);
    CHECK_EQ(s.cpu_id, 0);
    CHECK_EQ(s.spr[PPC_SPR_EAR], 0);

    s.cpu_id = 1;
    s.spr[PPC_SPR_EAR] = 1;
    fw(NULL, 0, 4, MFSPR(3, PPC_SPR_EAR));
    ppc_step(&s);
    CHECK_EQ(s.gpr[3], 1);

    setup(&s, &b);
    fw(NULL, 0, 4, MFSPR(3, PPC_SPR_EAR));
    ppc_step(&s);
    CHECK_EQ(s.gpr[3], 0);

    /*
     * EAR is writable. Exception handlers read and set its bit 31 to detect nested
     * entry. Keep the register state separate from the machine's bookkeeping CPU
     * ID.
     */
    setup(&s, &b);
    fw(NULL, 0, 4, 0x38000002u);          /* li r0,2 */
    fw(NULL, 4, 4, MTSPR(0, PPC_SPR_EAR)); /* mtspr ear,r0 */
    ppc_step(&s);
    ppc_step(&s);
    CHECK_EQ(s.spr[PPC_SPR_EAR], 2);
    CHECK_EQ(s.cpu_id, 0);
    setup(&s, &b);
    fw(NULL, 0, 4, 0x3c008000u);          /* lis r0,0x8000 */
    fw(NULL, 4, 4, MTSPR(0, PPC_SPR_EAR));
    fw(NULL, 8, 4, MFSPR(3, PPC_SPR_EAR));
    ppc_step(&s); ppc_step(&s); ppc_step(&s);
    CHECK_EQ(s.gpr[3], 0x80000000u);

    /*
     * Reproduce the kernel sequence at 0x550fc: mfspr r3,ear / andi. r3,r3,0xf /
     * bclr.
     */
    setup(&s, &b);
    s.cpu_id = 1;
    s.spr[PPC_SPR_EAR] = 1;
    fw(NULL, 0, 4, MFSPR(3, PPC_SPR_EAR));
    fw(NULL, 4, 4, 0x7063000fu);           /* andi. r3,r3,0xf */
    fw(NULL, 8, 4, 0x4e800020u);           /* bclr */
    ppc_step(&s);
    ppc_step(&s);
    CHECK_EQ(s.gpr[3], 1);
    CHECK_EQ((s.cr >> 28) & 0xfu, 0x4);

    printf("test_ear: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
