/*
 * PIC reset and initialization values come from original hardware traces.
 */

#include "core/pic.h"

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
        long long g = (long long)(got);                                       \
        long long w = (long long)(want);                                      \
        if (g != w) {                                                        \
            fprintf(stderr, "FAIL %s:%d: got %lld want %lld\n",               \
                    __FILE__, __LINE__, g, w);                               \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)

static void test_reset(void)
{
    pic_pair p;
    pic_reset(&p);

    for (int i = 0; i < 2; i++) {
        CHECK_EQ(p.pic[i].irr, 0);
        CHECK_EQ(p.pic[i].isr, 0);
        CHECK_EQ(p.pic[i].imr, 0xff);
        CHECK_EQ(p.pic[i].lines, 0);
        CHECK_EQ(p.pic[i].icw1, 0);
        CHECK_EQ(p.pic[i].icw2, 0);
        CHECK_EQ(p.pic[i].icw3, 0);
        CHECK_EQ(p.pic[i].icw4, 0);
        CHECK_EQ(p.pic[i].elcr, 0);
        CHECK_EQ(p.pic[i].out, 0);
        CHECK_EQ(p.pic[i].init, 0);
    }
}

static void test_icw_sequence(void)
{
    pic_pair p;

    pic_reset(&p);
    CHECK(pic_io_write(&p, PIC0_CMD, 0x11) == 1);
    CHECK_EQ(p.pic[0].icw1, 0x11);
    CHECK_EQ(p.pic[0].init, 1);
    CHECK_EQ(p.pic[0].imr, 0x00);      /* ICW1 clears IMR even though reset masks all lines. */
    CHECK_EQ(p.pic[0].icw2, 0);
    CHECK_EQ(p.pic[0].icw3, 0);
    CHECK_EQ(p.pic[0].icw4, 0);

    CHECK(pic_io_write(&p, PIC0_DATA, 0x20) == 1);
    CHECK_EQ(p.pic[0].icw2, 0x20);
    CHECK_EQ(p.pic[0].init, 2);
    CHECK_EQ(p.pic[0].vector_base, 0x20);

    CHECK(pic_io_write(&p, PIC0_DATA, 0x04) == 1);
    CHECK_EQ(p.pic[0].icw3, 0x04);
    CHECK_EQ(p.pic[0].init, 3);
    CHECK_EQ(p.pic[0].cascade, 0x04);

    CHECK(pic_io_write(&p, PIC0_DATA, 0x01) == 1);
    CHECK_EQ(p.pic[0].icw4, 0x01);
    CHECK_EQ(p.pic[0].init, 0);
    CHECK_EQ(p.pic[0].auto_eoi, 0);

    /* The vector base uses only the upper five bits of ICW2. */
    pic_reset(&p);
    pic_io_write(&p, PIC0_CMD, 0x11);
    pic_io_write(&p, PIC0_DATA, 0x2f);   /* ICW2 */
    CHECK_EQ(p.pic[0].vector_base, 0x28);
}

static void test_icw1_clears(void)
{
    pic_pair p;
    pic_reset(&p);

    pic_io_write(&p, PIC0_CMD, 0x11);
    pic_io_write(&p, PIC0_DATA, 0x20);
    pic_io_write(&p, PIC0_DATA, 0x04);
    pic_io_write(&p, PIC0_DATA, 0x01);
    CHECK_EQ(p.pic[0].icw2, 0x20);
    CHECK_EQ(p.pic[0].icw3, 0x04);
    CHECK_EQ(p.pic[0].icw4, 0x01);

    /*
     * Rewriting ICW1 restarts initialization and clears IMR while preserving
     * ICW2-ICW4. The original shows this after "20:11 21:20 21:04 21:01 20:11".
     */
    p.pic[0].imr = 0x0f;
    pic_io_write(&p, PIC0_CMD, 0x11);
    CHECK_EQ(p.pic[0].icw2, 0x20);
    CHECK_EQ(p.pic[0].icw3, 0x04);
    CHECK_EQ(p.pic[0].icw4, 0x01);
    CHECK_EQ(p.pic[0].imr, 0x00);
    CHECK_EQ(p.pic[0].init, 1);
}

static void test_ocw1(void)
{
    pic_pair p;
    pic_reset(&p);

    /* Outside initialization the data port is OCW1. */
    CHECK(pic_io_write(&p, PIC0_DATA, 0x00) == 1);
    CHECK_EQ(p.pic[0].imr, 0x00);

    CHECK(pic_io_write(&p, PIC0_DATA, 0x0f) == 1);
    CHECK_EQ(p.pic[0].imr, 0x0f);

    CHECK(pic_io_write(&p, PIC0_DATA, 0xff) == 1);
    CHECK_EQ(p.pic[0].imr, 0xff);

    pic_pair q;
    pic_reset(&q);
    pic_io_write(&q, PIC0_DATA, 0x0f);
    CHECK_EQ(q.pic[0].imr, 0x0f);
    pic_io_write(&q, PIC0_CMD, 0x11);
    CHECK_EQ(q.pic[0].imr, 0x00);

    CHECK(pic_io_write(&p, PIC1_DATA, 0x00) == 1);
    CHECK_EQ(p.pic[1].imr, 0x00);
}

static void test_slave(void)
{
    pic_pair p;
    pic_reset(&p);

    pic_io_write(&p, PIC1_CMD,  0x11);
    pic_io_write(&p, PIC1_DATA, 0x28);
    pic_io_write(&p, PIC1_DATA, 0x02);
    pic_io_write(&p, PIC1_DATA, 0x01);

    CHECK_EQ(p.pic[1].icw1, 0x11);
    CHECK_EQ(p.pic[1].icw2, 0x28);
    CHECK_EQ(p.pic[1].icw3, 0x02);
    CHECK_EQ(p.pic[1].icw4, 0x01);
    CHECK_EQ(p.pic[1].init, 0);
    CHECK_EQ(p.pic[1].vector_base, 0x28);

    CHECK_EQ(p.pic[0].icw1, 0);
    CHECK_EQ(p.pic[0].imr, 0xff);
}

static void test_port_ownership(void)
{
    pic_pair p;
    pic_reset(&p);

    CHECK(pic_io_write(&p, PIC0_CMD,  0x11) == 1);
    CHECK(pic_io_write(&p, PIC0_DATA, 0x20) == 1);
    CHECK(pic_io_write(&p, PIC1_CMD,  0x11) == 1);
    CHECK(pic_io_write(&p, PIC1_DATA, 0x28) == 1);

    CHECK(pic_io_write(&p, 0x40, 0xff) == 0);
    CHECK(pic_io_write(&p, 0x43, 0xff) == 0);
    CHECK(pic_io_write(&p, 0x70, 0xff) == 0);
    CHECK(pic_io_write(&p, 0x00, 0xff) == 0);
    CHECK(pic_io_write(&p, 0x60, 0xff) == 0);

    uint8_t v;
    CHECK(pic_io_read(&p, PIC0_DATA, &v) == 1);
    CHECK_EQ(v, 0x00);
    CHECK(pic_io_read(&p, 0x40, &v) == 0);
}

static void test_interrupt_lines(void)
{
    pic_pair p;
    pic_reset(&p);

    /*
     * IMR gates INT, so a masked IRQ still appears in IRR. The original masked PIT
     * probe logs "pic0: irr=01 lines=01 out=0".
     */
    pic_raise(&p, 3, 1);
    CHECK_EQ(p.pic[0].lines, 0x08);
    CHECK_EQ(p.pic[0].irr, 0x08);
    CHECK_EQ(p.pic[0].out, 0);
    CHECK_EQ(pic_pending(&p), 0);

    pic_raise(&p, 3, 0);
    CHECK_EQ(p.pic[0].lines, 0);

    pic_io_write(&p, PIC0_DATA, 0x00);   /* OCW1: imr=0 */
    pic_raise(&p, 3, 1);
    CHECK_EQ(p.pic[0].irr, 0x08);
    CHECK_EQ(p.pic[0].out, 1);
    CHECK_EQ(pic_pending(&p), 1);

    pic_raise(&p, 3, 0);
    CHECK_EQ(p.pic[0].irr, 0x00);
    CHECK_EQ(p.pic[0].out, 0);

    /* Mask IRQ3 alone to check that it latches without asserting INT. */
    pic_io_write(&p, PIC0_DATA, 0x08);
    pic_raise(&p, 3, 1);
    CHECK_EQ(p.pic[0].irr, 0x08);
    CHECK_EQ(p.pic[0].out, 0);
    pic_raise(&p, 5, 1);
    CHECK_EQ(p.pic[0].irr, 0x28);        /* IRQ3 | IRQ5 */
    CHECK_EQ(p.pic[0].out, 1);
}

/* ---------------- EOI ---------------- */

static void test_eoi(void)
{
    pic_pair p;
    pic_reset(&p);
    pic_io_write(&p, PIC0_DATA, 0x00);

    pic_io_write(&p, PIC0_CMD,  0x11);
    pic_io_write(&p, PIC0_DATA, 0x20);
    pic_io_write(&p, PIC0_DATA, 0x04);
    pic_io_write(&p, PIC0_DATA, 0x01);
    pic_io_write(&p, PIC0_DATA, 0x00);

    pic_raise(&p, 5, 1);
    const int v = pic_acknowledge(&p);
    CHECK_EQ(v, 0x25);                    /* vector_base + IRQ5 */
    CHECK_EQ(p.pic[0].irr, 0x00);
    CHECK_EQ(p.pic[0].isr, 0x20);

    CHECK(pic_io_write(&p, PIC0_CMD, PIC_OCW2_EOI) == 1);
    CHECK_EQ(p.pic[0].isr, 0x00);

    CHECK_EQ(pic_acknowledge(&p), -1);
}

static void test_cascade(void)
{
    pic_pair p;
    pic_reset(&p);

    pic_io_write(&p, PIC0_CMD,  0x11);
    pic_io_write(&p, PIC0_DATA, 0x20);
    pic_io_write(&p, PIC0_DATA, 0x04);
    pic_io_write(&p, PIC0_DATA, 0x01);
    pic_io_write(&p, PIC0_DATA, 0x00);

    pic_io_write(&p, PIC1_CMD,  0x11);
    pic_io_write(&p, PIC1_DATA, 0x28);
    pic_io_write(&p, PIC1_DATA, 0x02);
    pic_io_write(&p, PIC1_DATA, 0x01);
    pic_io_write(&p, PIC1_DATA, 0x00);

    CHECK_EQ(p.pic[0].single, 0);
    CHECK_EQ(p.pic[0].cascade, 0x04);

    pic_raise(&p, 9, 1);
    CHECK_EQ(p.pic[1].irr, 0x02);        /* 9-8=1 */
    /* ICW3 on the master is a bitmap. A value of 0x04 connects the slave to IRQ2. */
    CHECK_EQ(p.pic[0].irr, 0x04);

    /* The slave vector base already includes its IRQ offset. */
    const int v = pic_acknowledge(&p);
    CHECK_EQ(v, 0x28 + 1);
    CHECK_EQ(p.pic[1].irr, 0x00);
    CHECK_EQ(p.pic[0].irr, 0x00);
}

int main(void)
{
    test_reset();
    test_icw_sequence();
    test_icw1_clears();
    test_ocw1();
    test_slave();
    test_port_ownership();
    test_interrupt_lines();
    test_eoi();
    test_cascade();

    if (failures) {
        fprintf(stderr, "test_pic: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_pic: all %d checks passed\n", checks);
    return 0;
}
