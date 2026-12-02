#include "core/irq.h"

#include <string.h>

void irq_init(irq_ctrl *c, pic_pair *pic, ppc_state *cpu0, ppc_state *cpu1)
{
    memset(c, 0, sizeof(*c));
    c->pic   = pic;
    c->cpu[0] = cpu0;
    c->cpu[1] = cpu1;
    c->ncpu  = cpu1 ? 2 : 1;
}

int irq_line_routed(irq_ctrl *c, unsigned line, int pic_input, int level)
{
    /* Track the global IRQ line independently of the optional 8259 input.
     * SCSI line 21, for example, reaches the CPU without going through the PIC. */

    const uint32_t mask = 1u << (line & 0x1fu);
    const uint32_t old  = c->lines;
    c->lines = level ? (old | mask) : (old & ~mask);

    const int changed = (c->lines != old);

    if (changed) {
        if (c->irq_log)
            c->irq_log(c->log_user, (int)(line & 0x1fu),
                       level ? 1 : 0, c->lines);
        for (int cpu = 0; cpu < 2; cpu++) {
            if (!c->cpu[cpu]) continue;
            c->pending[cpu] = ((c->imask[cpu] & c->lines) != 0);
        }
        /* Leave the doorbell to the cross-processor path. A device IRQ only
         * updates the global line bitmap and pending flags. */
    }

    if (pic_input >= 0 && pic_input < 16) {
        pic_raise(c->pic, (unsigned)pic_input, level);
        irq_sync_pic(c);
    }

    /* An asserted line must pass a CPU's imask and, if routed to the PIC,
     * the corresponding 8259 mask. */
    if (level == 0) return 0;

    int imask_ok = 0;
    for (int cpu = 0; cpu < 2; cpu++) {
        if (c->cpu[cpu] && (c->imask[cpu] & mask)) { imask_ok = 1; break; }
    }
    if (!imask_ok) return 0;

    if (pic_input >= 0 && pic_input < 16) {
        const pic8259 *q = &c->pic->pic[pic_input < 8 ? 0 : 1];
        const unsigned bit = (unsigned)pic_input & 7u;
        if (q->imr & (1u << bit)) return 0;
    }
    return 1;
}

/* On BeBox the master 8259 INT output is global interrupt line 5. */
void irq_sync_pic(irq_ctrl *c)
{
    irq_line_routed(c, 5, -1, pic_pending(c->pic));
}

int irq_line(irq_ctrl *c, unsigned line, int level)
{
    return irq_line_routed(c, line, line < 16 ? (int)line : -1, level);
}

int irq_ready_cpu(const irq_ctrl *c, int cpu)
{
    if (cpu < 0 || cpu > 1 || !c->cpu[cpu]) return 0;

    if (!(c->cpu[cpu]->msr & PPC_MSR_EE)) return 0;

    /* Global device interrupts and cross-processor SMI can wake the CPU
     * without a pending 8259 request. */
    if (c->pending[cpu]) return 1;

    if (c->smi[cpu]) return 1;

    return 0;
}

int irq_ready(const irq_ctrl *c)
{
    if (irq_ready_cpu(c, 0)) return 1;
    if (c->ncpu > 1 && irq_ready_cpu(c, 1)) return 1;
    return 0;
}

int irq_deliver(irq_ctrl *c, int cpu)
{
    if (!irq_ready_cpu(c, cpu)) return 0;

    /* Taking the PPC exception leaves the PIC request pending until IACK. */
    const int is_smi = c->smi[cpu] != 0;
    ppc_state *s = c->cpu[cpu];

    if (s->mmu_603) {
        ppc_raise(s, is_smi ? PPC_VEC_SMI : PPC_VEC_EXTERNAL);
    } else {
        s->srr0 = s->pc;
        s->srr1 = s->msr;
        s->msr &= ~(PPC_MSR_EE | PPC_MSR_RI);
        s->pc = is_smi ? PPC_VEC_SMI : PPC_VEC_EXTERNAL;
    }

    c->interrupts++;
    /* Clear the consumed doorbell so it cannot keep the CPU awake. */
    c->doorbell[cpu] = 0;

    return 1;
}

void irq_return(irq_ctrl *c)
{
    /* Compatibility helper for CPU 0. The interpreter handles guest rfi. */
    ppc_state *s = c->cpu[0];
    if (!s) return;

    /* rfi：MSR ← srr1，pc ← srr0 */
    s->msr = s->srr1;
    s->pc  = s->srr0;
}

void irq_set_imask(irq_ctrl *c, unsigned cpu, uint32_t mask)
{
    if (cpu > 1) return;
    c->imask[cpu] = mask;
    c->pending[cpu] = mask ? ((mask & c->lines) != 0) : 0;

    /* A zero interrupt mask also clears the CPU's doorbell. */
    if (!mask) c->doorbell[cpu] = 0;
}

/* Cross-processor SMI and TLBISYNC routing. */
typedef struct {
    uint32_t mask;
    int      cpu;
    int      invert;
    int      is_smi;
} crossproc_ent;

static const crossproc_ent k_crossproc[] = {
    { 0x40000000u, 0, 0, 1 },
    { 0x20000000u, 1, 0, 1 },
    { 0x08000000u, 0, 1, 0 },
    { 0x04000000u, 1, 1, 0 },
};

int irq_crossproc(irq_ctrl *c, uint32_t val)
{
    if (!c) return 0;

    const uint32_t before = c->smi_bits;
    if (val & 0x80000000u)
        c->smi_bits |=  (val & 0x7fffffffu);
    else
        c->smi_bits &= ~(val & 0x7fffffffu);

    const uint32_t diff = c->smi_bits ^ before;
    if (!diff) return 0;

    int woke = 0;
    for (unsigned i = 0; i < sizeof(k_crossproc) / sizeof(k_crossproc[0]); i++) {
        const crossproc_ent *e = &k_crossproc[i];
        if (!(e->mask & diff)) continue;
        if (e->cpu >= c->ncpu) continue;

        const int asserted = (c->smi_bits & e->mask) != 0;
        const int v = e->invert ? !asserted : asserted;
        if (e->is_smi) {
            c->smi[e->cpu] = v;
            c->doorbell[e->cpu] = 1;
            woke = 1;
        }
        if (c->crossproc_log)
            c->crossproc_log(c->log_user, e->cpu,
                             v ? "assert" : "clear",
                             e->is_smi ? "SMI" : "TLBISYNC");
    }
    return woke;
}
