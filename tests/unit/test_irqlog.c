/*
 * Match the original -v traces. IRQ lines log the full updated bitmap only on a
 * transition. Cross-processor requests use bit 31 for assert/clear and the low bits
 * for the mask. Only SMI updates the doorbell.
 */
#include "core/irq.h"
#include "core/pic.h"

#include <stdio.h>
#include <string.h>

static int failures, checks;
#define CHECK_STR(a, b)                                                   \
    do {                                                                  \
        checks++;                                                         \
        if (strcmp((a), (b)) != 0) { failures++;                          \
            printf("FAIL %s:%d: got \"%s\" want \"%s\"\n",                \
                   __FILE__, __LINE__, (a), (b)); }                       \
    } while (0)
#define CHECK_EQ(a, b)                                                    \
    do {                                                                  \
        checks++;                                                         \
        long va_ = (long)(a), vb_ = (long)(b);                            \
        if (va_ != vb_) { failures++;                                     \
            printf("FAIL %s:%d: got %ld want %ld\n",                      \
                   __FILE__, __LINE__, va_, vb_); }                       \
    } while (0)

static char  g_last[256];
static int   g_n;

static void cap_irq(void *u, int line, int level, uint32_t lines)
{
    (void)u;
    snprintf(g_last, sizeof g_last, "irq: bit %d %s -> %08x",
             line, level ? "on" : "off", lines);
    g_n++;
}

static void cap_cross(void *u, int cpu, const char *what, const char *kind)
{
    (void)u;
    snprintf(g_last, sizeof g_last, "crossproc: cpu%d %s %s",
             cpu, what, kind ? kind : "");
    g_n++;
}

static pic_pair g_pic;
static ppc_state g_c0, g_c1;

static void setup(irq_ctrl *c)
{
    pic_reset(&g_pic);
    memset(&g_c0, 0, sizeof g_c0);
    memset(&g_c1, 0, sizeof g_c1);
    memset(c, 0, sizeof *c);
    c->pic = &g_pic;
    c->ncpu = 2;
    c->cpu[0] = &g_c0;
    c->cpu[1] = &g_c1;
    c->imask[0] = c->imask[1] = 0xffffffffu;
    c->irq_log = cap_irq;
    c->crossproc_log = cap_cross;
    g_last[0] = 0;
    g_n = 0;
}

static void test_irq_line_format(void)
{
    irq_ctrl c;
    setup(&c);

    irq_line(&c, 13, 1);
    CHECK_EQ(g_n, 1);
    CHECK_STR(g_last, "irq: bit 13 on -> 00002000");
    CHECK_EQ(c.lines, 0x2000);

    irq_line(&c, 21, 1);
    CHECK_STR(g_last, "irq: bit 21 on -> 00202000");
    CHECK_EQ(c.lines, 0x00202000);

    irq_line(&c, 21, 0);
    CHECK_STR(g_last, "irq: bit 21 off -> 00002000");

    g_n = 0;
    irq_line(&c, 13, 1);
    irq_line(&c, 21, 0);
    CHECK_EQ(g_n, 0);
}

static void test_crossproc_assert_clear(void)
{
    irq_ctrl c;
    setup(&c);

    /* Set bit 31 to assert SMI for CPU 1 with mask 0x20000000. */
    irq_crossproc(&c, 0x80000000u | 0x20000000u);
    CHECK_EQ(g_n, 1);
    CHECK_STR(g_last, "crossproc: cpu1 assert SMI");
    CHECK_EQ(c.smi_bits, 0x20000000u);

    irq_crossproc(&c, 0x20000000u);
    CHECK_STR(g_last, "crossproc: cpu1 clear SMI");
    CHECK_EQ(c.smi_bits, 0x0u);
}

/* TLBISYNC is active-low in the log and does not drive the SMI line. */
static void test_tlbisync(void)
{
    irq_ctrl c;
    setup(&c);

    irq_crossproc(&c, 0x80000000u | 0x08000000u);
    CHECK_STR(g_last, "crossproc: cpu0 clear TLBISYNC");
    CHECK_EQ(c.smi[0], 0);
    CHECK_EQ(c.doorbell[0], 0);

    irq_crossproc(&c, 0x08000000u);
    CHECK_STR(g_last, "crossproc: cpu0 assert TLBISYNC");
    CHECK_EQ(c.smi[0], 0);
}

/* A request that leaves the bitmap unchanged is silent. */
static void test_crossproc_no_change(void)
{
    irq_ctrl c;
    setup(&c);
    g_n = 0;
    irq_crossproc(&c, 0x80000000u);
    irq_crossproc(&c, 0x00000000u);
    CHECK_EQ(g_n, 0);
}

int main(void)
{
    test_irq_line_format();
    test_crossproc_assert_clear();
    test_tlbisync();
    test_crossproc_no_change();
    printf("test_irqlog: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
