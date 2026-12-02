/*
 * Original writes to imask at +0x0f0/+0x1f0 set payload bits when bit 31 is set and
 * clear them when bit 31 is clear. A lone write to a zero mask cannot distinguish
 * setting bits from replacing the mask. The original's sequential writes produce
 * imask0=0x40200020. Other mailbox registers accept writes with bit 31 set and mask
 * that bit on readback.
 */
#include "core/machine.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CK(c) do{ if(!(c)){ printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); fails++; } }while(0)

static uint32_t rd32(machine *m, uint32_t ea)
{
    uint32_t v = 0xdeadc0de;
    m->cpu.bus.read(m->cpu.bus.user, ea, 4, &v);
    return v;
}

static void wr32(machine *m, uint32_t ea, uint32_t v)
{
    m->cpu.bus.write(m->cpu.bus.user, ea, 4, v);
}

static void check(const char *nm, machine *m, uint32_t off,
                  uint32_t wr, uint32_t want)
{
    const uint32_t ea = MACH_MB_BASE + off;
    wr32(m, ea, wr);
    const uint32_t got = rd32(m, ea);
    if (got != want) printf("  %s: wrote %08x read %08x expected %08x\n", nm, wr, got, want);
    CK(got == want);
}

int main(void)
{
    machine m;
    machine_init(&m, 32, NULL, 0);

    /* Reset each target before testing the original single-write results. */
#define CLEAR_IMASK(off) do {                                            \
        wr32(&m, MACH_MB_BASE + (off), 0x7fffffffu);                      \
    } while (0)

    CLEAR_IMASK(MACH_MB_CPU0_IMASK);
    check("cpu0 imask", &m, MACH_MB_CPU0_IMASK, 0x92345678u, 0x12345678u);
    CLEAR_IMASK(MACH_MB_CPU0_IMASK);
    check("cpu0 imask", &m, MACH_MB_CPU0_IMASK, 0xdeadbeefu, 0x5eadbeefu);
    CLEAR_IMASK(MACH_MB_CPU0_IMASK);
    check("cpu0 imask", &m, MACH_MB_CPU0_IMASK, 0x88000000u, 0x08000000u);
    CLEAR_IMASK(MACH_MB_CPU1_IMASK);
    check("cpu1 imask", &m, MACH_MB_CPU1_IMASK, 0xdeadbeefu, 0x5eadbeefu);
    check("wakeup",     &m, MACH_MB_WAKEUP,     0xdeadbeefu, 0x5cadbeefu);
#undef CLEAR_IMASK

    wr32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK, 0x7fffffffu);
    wr32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK, 0xc0000000u);   /* |= 40000000 */
    CK(rd32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK) == 0x40000000u);
    wr32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK, 0x80000020u);   /* |= 00000020 */
    CK(rd32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK) == 0x40000020u);

    wr32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK, 0x0ffffffcu);   /* &= ~0ffffffc */
    CK(rd32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK) == 0x40000000u);

    wr32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK, 0x80000020u);
    CK(rd32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK) == 0x40000020u);
    wr32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK, 0x00000020u);
    CK(rd32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK) == 0x40000000u);

    /* The two CPUs have independent masks. */
    wr32(&m, MACH_MB_BASE + MACH_MB_CPU1_IMASK, 0x7fffffffu);
    wr32(&m, MACH_MB_BASE + MACH_MB_CPU1_IMASK, 0x88000000u);   /* |= 08000000 */
    CK(rd32(&m, MACH_MB_BASE + MACH_MB_CPU1_IMASK) == 0x08000000u);
    wr32(&m, MACH_MB_BASE + MACH_MB_CPU1_IMASK, 0xa0000000u);   /* |= 20000000 */
    CK(rd32(&m, MACH_MB_BASE + MACH_MB_CPU1_IMASK) == 0x28000000u);

    /* Both aliases expose the same set/clear register and CPU ID. */
    const uint32_t wake = MACH_MB_BASE + MACH_MB_WAKEUP;
    wr32(&m, wake, 0x7fffffffu);
    wr32(&m, wake, 0xa8000000u);
    CK(rd32(&m, wake + 4) == 0x28000000u);
    wr32(&m, wake + 4, 0x20000000u);
    CK(rd32(&m, wake) == 0x08000000u);
    CK(m.irq.smi[1] == 0);
    wr32(&m, wake, 0xa0000000u);
    CK(m.irq.smi[1] == 1);
    m.cur_cpu = 1;
    CK(rd32(&m, wake) == 0x2a000000u);
    m.cur_cpu = 0;
    wr32(&m, 0x120403f0u, 0x20000000u);
    CK(rd32(&m, wake) == 0x28000000u);
    CK(m.irq.smi[1] == 1);

    /* A real firmware release resets the secondary core into its ROM. */
    const uint32_t reset = MACH_MB_BASE + MACH_MB_CPU1_RESET;
    const uint8_t rom[] = {0};
    bebus_set_rom(&m.bus, rom, sizeof rom);
    m.cpu1.gpr[7] = 0x1234;
    wr32(&m, reset, 0x82000000u);
    CK(!m.cpu1_started && m.cpu1.gpr[7] == 0x1234);
    wr32(&m, reset, 0xa0000000u);
    CK(m.cpu1_started && m.cpu1.pc == 0xfff00100u);
    CK(m.cpu1.msr == PPC_MSR_IP);
    CK(m.cpu1.gpr[7] == 0);
    CK(m.cpu1.bus.user == &m && m.cpu1.cpu_id == 1);
    m.cpu1.gpr[7] = 0x5678;
    wr32(&m, reset, 0xa0000000u);
    CK(m.cpu1.gpr[7] == 0x5678);
    wr32(&m, reset, 0x20000000u);
    CK(!m.cpu1_started);
    wr32(&m, reset, 0xa0000000u);
    CK(m.cpu1_started && m.cpu1.pc == 0xfff00100u && m.cpu1.gpr[7] == 0);

    wr32(&m, 0x1000, 0xdeadbeefu);
    CK(rd32(&m, 0x1000) == 0xdeadbeefu);
    wr32(&m, 0x0800000, 0x12345678u);
    CK(rd32(&m, 0x0800000) == 0x12345678u);

    CK(rd32(&m, MACH_MB_BASE + MACH_MB_CPU0_IMASK) == 0x40000000u);

    machine_free(&m);
    printf("test_mailbox: %s (%d failures)\n",
           fails ? "FAILED" : "all checks passed", fails);
    return fails ? 1 : 0;
}
