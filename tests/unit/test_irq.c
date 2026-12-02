/*
 * Check external interrupt delivery and rfi restoration. The original ROM-less
 * trace did not establish when the guest reaches vector 0x500.
 */

#include "core/irq.h"
#include "core/pic.h"
#include "cpu/ppc.h"

#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        unsigned long long g = (unsigned long long)(got);                     \
        unsigned long long w = (unsigned long long)(want);                    \
        if (g != w) {                                                        \
            fprintf(stderr, "FAIL %s:%d: got %llx want %llx\n",               \
                    __FILE__, __LINE__, g, w);                               \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

static void setup(irq_ctrl *c, pic_pair *p, ppc_state *s)
{
    pic_reset(p);
    pic_io_write(p, PIC0_CMD,  0x11);
    pic_io_write(p, PIC0_DATA, 0x20);
    pic_io_write(p, PIC0_DATA, 0x04);
    pic_io_write(p, PIC0_DATA, 0x01);
    pic_io_write(p, PIC0_DATA, 0x00);

    ppc_reset(s);
    irq_init(c, p, s, NULL);
    /*
     * The CPU interrupt mask enables individual lines. The original resets it to
     * zero and the kernel sets bits via mailbox 0x7ffff0f0. Enable all lines here
     * unless a case tests that mask.
     */
    irq_set_imask(c, 0, 0xffffffffu);
}

static void test_ready_conditions(void)
{
    pic_pair p;
    ppc_state s;
    irq_ctrl c;
    setup(&c, &p, &s);

    /* Reset MSR 0xa000 already includes EE. */
    s.msr &= ~PPC_MSR_EE;

    CHECK_EQ(irq_ready(&c), 0);

    irq_line(&c, 0, 1);
    CHECK_EQ(pic_pending(&p), 1);
    CHECK_EQ(irq_ready(&c), 0);

    s.msr |= PPC_MSR_EE;
    CHECK_EQ(irq_ready(&c), 1);

    /*
     * Unlike the PIC's IMR, the CPU mask has active-high enable bits: (imask &
     * lines) != 0.
     */
    irq_set_imask(&c, 0, 0);
    CHECK_EQ(irq_ready(&c), 0);
    irq_set_imask(&c, 0, 0x1);
    CHECK_EQ(irq_ready(&c), 1);

    irq_line(&c, 0, 0);
    CHECK_EQ(irq_ready(&c), 0);
}

static void test_masked_line(void)
{
    pic_pair p;
    ppc_state s;
    irq_ctrl c;
    setup(&c, &p, &s);
    s.msr |= PPC_MSR_EE;

    pic_io_write(&p, PIC0_DATA, 0x08);

    CHECK_EQ(irq_line(&c, 3, 1), 0);

    /*
     * CPU-side pending is independent of the PIC mask: (imask & lines) != 0 in the
     * original FUN_00401070.
     */
    CHECK_EQ(c.pending[0], 1);
    CHECK_EQ(irq_ready(&c), 1);

    CHECK_EQ(irq_line(&c, 5, 1), 1);
    CHECK_EQ(irq_ready(&c), 1);
}

static void test_deliver(void)
{
    pic_pair p;
    ppc_state s;
    irq_ctrl c;
    setup(&c, &p, &s);
    s.msr |= PPC_MSR_EE;

    s.pc  = 0x12345678;
    s.msr |= PPC_MSR_FP;

    irq_line(&c, 5, 1);

    const uint32_t saved_msr = s.msr;
    CHECK_EQ(irq_deliver(&c, 0), 1);

    CHECK_EQ(s.srr0, 0x12345678);
    CHECK_EQ(s.srr1, saved_msr);

    CHECK_EQ(s.pc, PPC_VEC_EXTERNAL);
    CHECK_EQ(s.pc, 0x500);

    CHECK_EQ(s.msr & PPC_MSR_EE, 0);
    CHECK_EQ(s.msr & PPC_MSR_RI, 0);
    CHECK_EQ(s.msr & PPC_MSR_FP, PPC_MSR_FP);

    /* The PIC remains pending while the PPC has disabled external interrupts. */
    CHECK_EQ(c.interrupts, 1);
    CHECK_EQ(c.pending[0], 1);
    CHECK_EQ(p.pic[0].irr, 0x20);
    CHECK_EQ(pic_acknowledge(&p), 0x25);
    irq_sync_pic(&c);

    /* Without auto-EOI, acknowledgment moves the request from IRR to ISR. */
    CHECK_EQ(p.pic[0].irr, 0x00);
    CHECK_EQ(p.pic[0].isr, 0x20);    /* IRQ5 */

    CHECK_EQ(irq_deliver(&c, 0), 0);
    CHECK_EQ(c.interrupts, 1);
}

static void test_return(void)
{
    pic_pair p;
    ppc_state s;
    irq_ctrl c;
    setup(&c, &p, &s);
    s.msr |= PPC_MSR_EE;
    s.pc  = 0xdead0000;

    /* Use IRQ6 to avoid the cascade on IRQ2. */
    irq_line(&c, 6, 1);
    const uint32_t before_msr = s.msr;
    CHECK_EQ(irq_deliver(&c, 0), 1);

    CHECK_EQ(s.pc, 0x500);
    CHECK_EQ(s.msr & PPC_MSR_EE, 0);

    irq_return(&c);
    CHECK_EQ(s.pc, 0xdead0000);
    CHECK_EQ(s.msr, before_msr);
    CHECK(s.msr & PPC_MSR_EE);
}

static void test_no_deliver_without_ee(void)
{
    pic_pair p;
    ppc_state s;
    irq_ctrl c;
    setup(&c, &p, &s);

    s.pc = 0x100;
    /* Reset MSR 0xa000 already includes EE. */
    s.msr &= ~PPC_MSR_EE;
    irq_line(&c, 1, 1);

    CHECK_EQ(irq_deliver(&c, 0), 0);
    CHECK_EQ(s.pc, 0x100);
    CHECK_EQ(s.srr0, 0);
    CHECK_EQ(c.interrupts, 0);

    /* The PIC retains its unacknowledged request. */
    CHECK_EQ(p.pic[0].irr, 0x02);
}

static void test_multiple(void)
{
    pic_pair p;
    ppc_state s;
    irq_ctrl c;
    setup(&c, &p, &s);
    s.msr |= PPC_MSR_EE;

    for (int i = 0; i < 3; i++) {
        s.pc = 0x1000 + (uint32_t)i * 4;
        irq_line(&c, 4, 1);
        CHECK_EQ(irq_deliver(&c, 0), 1);
        CHECK_EQ(s.srr0, 0x1000 + (uint32_t)i * 4);
        /* Issue EOI so the PIC can deliver the next interrupt. */
        CHECK_EQ(pic_acknowledge(&p), 0x24);
        irq_line(&c, 4, 0);
        irq_return(&c);
        pic_io_write(&p, PIC0_CMD, PIC_OCW2_EOI);
        CHECK_EQ(p.pic[0].isr, 0);
    }
    CHECK_EQ(c.interrupts, 3);
}

static void test_slave_irq(void)
{
    pic_pair p;
    ppc_state s;
    irq_ctrl c;
    setup(&c, &p, &s);
    s.msr |= PPC_MSR_EE;

    pic_io_write(&p, PIC1_CMD,  0x11);
    pic_io_write(&p, PIC1_DATA, 0x28);
    pic_io_write(&p, PIC1_DATA, 0x02);
    pic_io_write(&p, PIC1_DATA, 0x01);
    pic_io_write(&p, PIC1_DATA, 0x00);

    s.pc = 0x2000;
    irq_line(&c, 9, 1);
    CHECK_EQ(p.pic[1].irr, 0x02);
    /* Master ICW3 bit 2 reflects the slave cascade on IRQ2. */
    CHECK_EQ(p.pic[0].irr & 0x04, 0x04);

    CHECK_EQ(irq_ready(&c), 1);
    CHECK_EQ(irq_deliver(&c, 0), 1);
    CHECK_EQ(s.srr0, 0x2000);
    CHECK_EQ(pic_acknowledge(&p), 0x29);
    CHECK_EQ(p.pic[1].irr, 0x00);
}

int main(void)
{
    test_ready_conditions();
    test_masked_line();
    test_deliver();
    test_return();
    test_no_deliver_without_ee();
    test_multiple();
    test_slave_irq();

    if (failures) {
        fprintf(stderr, "test_irq: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_irq: all %d checks passed\n", checks);
    return 0;
}
