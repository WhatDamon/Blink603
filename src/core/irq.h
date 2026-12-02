/* Interrupt delivery for the two PowerPC CPUs. Device lines use the
 * BeBox interrupt bitmap, with an optional parallel route to the 8259.
 * Cross-processor SMI uses its own mailbox state. */

#ifndef BEBOX_IRQ_H
#define BEBOX_IRQ_H

#include <stdint.h>

#include "cpu/ppc.h"
#include "core/pic.h"

typedef struct {
    pic_pair *pic;

    ppc_state *cpu[2];
    int ncpu;

    /* Count of delivered exceptions. */
    uint32_t interrupts;

    /* Asserted global IRQ lines. This is the value printed as interrupts=. */
    uint32_t lines;

    uint32_t imask[2];      /* Per-CPU allow masks from the mailbox. */

    /* Cached result of (imask[cpu] & lines) != 0. */
    volatile int pending[2];

    /* Cross-processor mailbox state. SMI reaches its target CPU independently
     * of the PIC. TLBISYNC entries are logged. */
    uint32_t smi_bits;
    volatile int smi[2];
    volatile int doorbell[2];

    void *log_user;
    void (*crossproc_log)(void *user, int cpu, const char *what,
                          const char *kind);

    /* Log changes with the updated global line bitmap. */
    void (*irq_log)(void *user, int line, int level, uint32_t lines);
} irq_ctrl;

/* Global BeBox line numbers are independent of the 8259 input numbers. */
#define BEBUS_IRQ_LINE_IDE      7u
#define BEBUS_IRQ_LINE_NET     18u
#define BEBUS_IRQ_LINE_SCSI    21u
#define BEBUS_IRQ_LINE_PIT3    24u
#define BEBUS_IRQ_LINE_PIT2    25u
#define BEBUS_IRQ_LINE_PIT1    26u
#define BEBUS_IRQ_LINE_PIT0    27u

/* CPU 0 is required. Pass NULL for CPU 1 on a single-CPU machine. */
void irq_init(irq_ctrl *c, pic_pair *pic, ppc_state *cpu0, ppc_state *cpu1);

void irq_sync_pic(irq_ctrl *c);
/* Set a global line and optionally route it to a PIC input. A negative
 * input selects the global route alone. Return 1 for an unmasked assertion. */
int irq_line_routed(irq_ctrl *c, unsigned line, int pic_input, int level);
int irq_line(irq_ctrl *c, unsigned line, int level);

/* Deliver an eligible interrupt to CPU 0 or 1. Return 1 on delivery. */
int irq_deliver(irq_ctrl *c, int cpu);

/* Check whether the CPU can take a device interrupt or SMI with MSR[EE] set. */
int irq_ready_cpu(const irq_ctrl *c, int cpu);

/* Restore CPU 0's MSR and PC from SRR1 and SRR0. */
void irq_return(irq_ctrl *c);

/* Return whether either CPU can take an interrupt. */
int irq_ready(const irq_ctrl *c);

/* Bit 31 selects assertion or release. The remaining bits select mailbox
 * lines. A change updates the matching CPU state and rings its doorbell. */
int irq_crossproc(irq_ctrl *c, uint32_t val);

void irq_set_imask(irq_ctrl *c, unsigned cpu, uint32_t mask);

#endif /* BEBOX_IRQ_H */
