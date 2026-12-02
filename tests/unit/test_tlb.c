/*
 * The original FUN_00418c80 checks a 32-bit presence bitmap at ctx+0x1a4, with page
 * 0 in the high bit. A clear bit marks an absent page.
 */
#include "cpu/ppc.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static int failures = 0, checks = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)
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

#define XX(op,rd,ra,rb,xo,rc) \
    (((uint32_t)(op)<<26)|((uint32_t)(rd)<<21)|((uint32_t)(ra)<<16)| \
     ((uint32_t)(rb)<<11)|((uint32_t)(xo)<<1)|(uint32_t)(rc))

static void test_vector_constants(void)
{
    /* The original at 0x415b10 sets MSR[RI] for these three vectors. */
    CHECK_EQ(PPC_VEC_DSI, 0x1000);
    CHECK_EQ(PPC_VEC_ISI, 0x1100);
    CHECK(PPC_VEC_DSI  != PPC_VEC_DECREMENTER);
    CHECK(PPC_VEC_ISI  != PPC_VEC_SYSTEM_CALL);
}

static void test_default_off(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    CHECK_EQ(s.tlb_model_on, 0);
    CHECK_EQ(s.tlb_bitmap, 0);
    CHECK_EQ(s.tlb_ea_base, 0);
}

static void test_tlbia_clears(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_bitmap = 0xffffffffu;
    fw(NULL, 0, 4, XX(31, 0, 0, 0, 0x3f2, 0));
    ppc_step(&s);
    CHECK_EQ(s.tlb_bitmap, 0);
    CHECK_EQ(s.tlb_ops, 1);
}

static void test_tlbli_sets_bit(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    /* The bitmap spans 32 pages of 4 KiB starting at 0x1000. */
    s.tlb_ea_base = 0x1000;
    s.gpr[3] = 0x1000;
    fw(NULL, 0, 4, XX(31, 0, 0, 3, 0x132, 0));
    ppc_step(&s);
    CHECK_EQ(s.tlb_bitmap, 0x80000000u);
    s.gpr[3] = 0x2000;
    fw(NULL, 4, 4, XX(31, 0, 0, 3, 0x132, 0));
    ppc_step(&s);
    CHECK_EQ(s.tlb_bitmap, 0xc0000000u);
}

static void test_tlbie_clears_bit(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_ea_base = 0x1000;
    s.tlb_bitmap  = 0xffffffffu;
    s.gpr[3] = 0x1000;
    fw(NULL, 0, 4, XX(31, 0, 0, 3, 0x044, 0));
    ppc_step(&s);
    CHECK_EQ(s.tlb_bitmap, 0x7fffffffu);
}

static void test_out_of_range_ignored(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_ea_base = 0x1000;
    /* An out-of-range operation still increments the count. */
    s.gpr[3] = 0x1000000;
    fw(NULL, 0, 4, XX(31, 0, 0, 3, 0x132, 0));
    ppc_step(&s);
    CHECK_EQ(s.tlb_bitmap, 0);
    CHECK_EQ(s.tlb_ops, 1);
}

static void test_tlb_off_does_not_raise(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_ea_base = 0x1000;
    s.msr |= PPC_MSR_IR;
    s.tlb_bitmap = 0;
    /* A disabled TLB model does not raise an ISI on a fetch miss, even with IR set. */
    fw(NULL, 0, 4, 0x60000000u);              /* nop */
    ppc_step(&s);
    CHECK_EQ(s.pc, 4);
    CHECK_EQ(s.srr0, 0);
}

static void test_tlb_on_raises_isi(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_ea_base   = 0x1000;
    s.tlb_model_on  = 1;
    s.msr |= PPC_MSR_IR;
    s.tlb_bitmap = 0;
    s.pc = 0x1000;
    fw(NULL, 0x1000, 4, 0x60000000u);
    ppc_step(&s);
    CHECK_EQ(s.pc, PPC_VEC_ISI);
    CHECK_EQ(s.srr0, 0x1000);
    CHECK_EQ(s.tlb_imiss, 0x1000);
}

static void test_tlb_on_hit_ok(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_ea_base  = 0x1000;
    s.tlb_model_on = 1;
    s.msr |= PPC_MSR_IR;
    s.tlb_bitmap = 0xffffffffu;
    s.pc = 0x1000;
    fw(NULL, 0x1000, 4, 0x38000001u);         /* li r0,1 */
    ppc_step(&s);
    CHECK_EQ(s.pc, 0x1004);
    CHECK_EQ(s.gpr[0], 1);
}

static void test_reset_clears_tlb(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_bitmap = 0xdeadbeefu;
    s.tlb_ea_base = 0x2000;
    ppc_reset(&s);
    CHECK_EQ(s.tlb_bitmap, 0);
    CHECK_EQ(s.tlb_ea_base, 0);
    CHECK_EQ(s.tlb_ops, 0);
}


/*
 * On the original CPU 0, DCMP points to {0x80063800, 0x00080010} at 0x01033c00, and
 * DMISS is 0x80063800.
 */
static void test_dcmp_disabled_when_buf_zero(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_ea_base  = 0x1000;
    s.tlb_model_on = 1;
    s.msr |= PPC_MSR_IR;
    s.tlb_bitmap = 0;
    s.pc = 0x1000;
    fw(NULL, 0x1000, 4, 0x60000000u);
    /*
     * An unconfigured DCMP buffer leaves the pointer clear but still raises the
     * exception.
     */
    ppc_step(&s);
    CHECK_EQ(s.pc, PPC_VEC_ISI);
    CHECK_EQ(s.tlb_dcmp, 0);
}

static void test_dcmp_structure_written(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_ea_base   = 0x1000;
    s.tlb_model_on  = 1;
    s.msr |= PPC_MSR_IR;
    s.tlb_bitmap  = 0;
    s.tlb_dcmp_buf    = 0x4000;
    s.tlb_dcmp_stride = 16;
    s.pc = 0x1000;
    fw(NULL, 0x1000, 4, 0x60000000u);
    ppc_step(&s);

    CHECK_EQ(s.pc, PPC_VEC_ISI);
    CHECK_EQ(s.tlb_imiss, 0x1000);
    CHECK_EQ(s.tlb_dmiss, 0x1000);
    CHECK_EQ(s.tlb_dcmp, 0x4000);

    /*
     * The guest handler compares the first word at DCMP with DMISS. The next word
     * is the physical address.
     */
    uint32_t v0 = 0, v1 = 0;
    fr(NULL, 0x4000, 4, &v0);
    fr(NULL, 0x4004, 4, &v1);
    CHECK_EQ(v0, s.tlb_dmiss);
    CHECK_EQ(v1, 0x1000);
    CHECK_EQ(s.tlb_dcmp_cursor, 16);
}

static void test_dcmp_cursor_wraps(void)
{
    ppc_state s; ppc_bus b;
    setup(&s, &b);
    s.tlb_dcmp_buf    = 0x4000;
    s.tlb_dcmp_stride = 16;
    s.tlb_dcmp_cursor = 0xff0;        /* A 16-byte record at offset 0xff0 reaches the end of the ring. */
    s.tlb_ea_base  = 0x1000;
    s.tlb_model_on = 1;
    s.msr |= PPC_MSR_IR;
    s.pc = 0x1000;
    fw(NULL, 0x1000, 4, 0x60000000u);
    ppc_step(&s);
    CHECK_EQ(s.tlb_dcmp_cursor, 0);
}

static void test_603_data_miss_refill_and_invalidate(void)
{
    ppc_state s;
    ppc_bus b;
    setup(&s, &b);
    s.mmu_603 = 1;
    s.msr = PPC_MSR_DR | PPC_MSR_EE;
    s.spr[25] = 0x01000000u;
    s.sr[8] = 0x1234;
    s.gpr[3] = 0x99;
    s.gpr[4] = 0x80045100u;
    fw(NULL, 0, 4, 0x80640000u);       /* lwz r3,0(r4) */
    fw(NULL, 0x1100, 4, XX(31, 0, 0, 6, 978, 0)); /* tlbld r6 */
    fw(NULL, 0x1104, 4, 0x4c000064u);  /* rfi */
    fw(NULL, 0x3100, 4, 0xcafebabeu);

    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.pc, 0x1100);
    CHECK_EQ(s.srr0, 0);
    CHECK_EQ(s.tlb_dmiss, 0x80045100u);
    CHECK_EQ(s.tlb_dcmp, 0x80091a00u);
    CHECK_EQ(s.tlb_hash1, 0x01009c40u);
    CHECK_EQ(s.gpr[3], 0);             /* temporary bank */
    s.gpr[6] = s.tlb_dmiss;
    s.spr[982] = 0x3102u;             /* RPA: frame 0x3000, R=1, PP=2 */
    CHECK_EQ(ppc_run(&s, 2), 2);
    CHECK_EQ(s.pc, 0);
    CHECK_EQ(s.gpr[3], 0x99);
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.gpr[3], 0xcafebabeu);

    fw(NULL, 4, 4, XX(31, 0, 0, 6, 306, 0)); /* tlbie r6 */
    fw(NULL, 8, 4, 0x80640000u);
    CHECK_EQ(ppc_run(&s, 2), 2);
    CHECK_EQ(s.pc, 0x1100);
    CHECK_EQ(s.srr0, 8);
}

static void test_cross_page_data_access(void)
{
    const uint32_t ea = 0x80001ffdu;
    const uint32_t page1 = 0x3ffcu, page2 = 0x9000u;
    uint32_t value;

    for (unsigned read_only = 0; read_only < 3; read_only++) {
        ppc_state s;
        ppc_bus b;
        setup(&s, &b);
        s.mmu_603 = 1;
        s.msr = PPC_MSR_DR;
        s.gpr[4] = ea;
        s.tlb[0][1][0].compare = s.tlb[0][2][0].compare = 0x80000000u;
        s.tlb[0][1][0].effective_page = 0x80001000u;
        s.tlb[0][2][0].effective_page = 0x80002000u;
        s.tlb[0][1][0].rpa = 0x3080u | (read_only == 1 ? 3u : 2u);
        s.tlb[0][2][0].rpa = 0x9080u | (read_only == 2 ? 3u : 2u);
        fw(NULL, 0, 4, 0x80640000u); /* lwz r3,0(r4) */
        fw(NULL, 4, 4, 0x90a40000u); /* stw r5,0(r4) */
        fw(NULL, page1, 4, 0xaabbccddu);
        fw(NULL, page1 + 4, 4, 0x99999999u);
        fw(NULL, page2, 4, 0xeeff0011u);
        s.gpr[5] = 0x12345678u;

        CHECK_EQ(ppc_step(&s), 1);
        CHECK_EQ(s.gpr[3], 0xbbccddeeu);
        CHECK_EQ(ppc_step(&s), 1);
        CHECK_EQ(s.pc, read_only ? 0x300u : 8u);
        if (read_only) {
            CHECK_EQ(s.srr0, 4);
            CHECK_EQ(s.dar, read_only == 2 ? ea + 3 : ea);
            CHECK_EQ(s.dsisr, 0x0a000000u);
        }
        fr(NULL, page1, 4, &value);
        CHECK_EQ(value, read_only ? 0xaabbccddu : 0xaa123456u);
        fr(NULL, page1 + 4, 4, &value);
        CHECK_EQ(value, 0x99999999u);
        fr(NULL, page2, 4, &value);
        CHECK_EQ(value, read_only ? 0xeeff0011u : 0x78ff0011u);
    }
}

static void test_603_instruction_miss(void)
{
    ppc_state s;
    ppc_bus b;
    setup(&s, &b);
    s.mmu_603 = 1;
    s.msr = PPC_MSR_IR | PPC_MSR_DR | PPC_MSR_FP;
    s.pc = 0x563e0;
    s.cr = 0x22000000;
    s.sr[0] = 0x20000c70;
    s.spr[PPC_SPR_SDR1] = 0x01000003;
    s.gpr[1] = 0x01fffd90;
    s.gpr[4] = 0x2000;

    /* Windows v1.0 first CPU0 hit at the instruction-miss vector. */
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.pc, 0x1000);
    CHECK_EQ(s.srr0, 0x563e0);
    CHECK_EQ(s.srr1, 0x20042030);
    CHECK_EQ(s.msr, PPC_MSR_TGPR);
    CHECK_EQ(s.gpr[1], 0);
    CHECK_EQ(s.gpr[4], 0x2000);
    CHECK_EQ(s.tlb_imiss, 0x563e0);

    /* Refill ITLB and retry the instruction at the translated address. */
    fw(NULL, 0x1000, 4, XX(31, 0, 0, 6, 1010, 0));
    fw(NULL, 0x1004, 4, 0x4c000064u); /* rfi */
    fw(NULL, 0x53e0, 4, 0x38a00007u); /* li r5,7 */
    s.gpr[6] = s.tlb_imiss;
    s.spr[PPC_SPR_RPA] = 0x5102;
    CHECK_EQ(ppc_run(&s, 3), 3);
    CHECK_EQ(s.gpr[5], 7);
    CHECK_EQ(s.gpr[1], 0x01fffd90);
    CHECK_EQ(s.msr, PPC_MSR_IR | PPC_MSR_DR | PPC_MSR_FP);
}

static void test_603_exception_clears_relocation(void)
{
    ppc_state s;
    ppc_bus b;
    setup(&s, &b);
    s.mmu_603 = 1;
    s.msr = PPC_MSR_IR | PPC_MSR_DR | PPC_MSR_EE | PPC_MSR_FP;
    s.pc = 0x2000;
    s.gpr[2] = 7;
    fw(NULL, PPC_VEC_DECREMENTER, 4, 0x38400008u); /* li r2,8 */
    fw(NULL, PPC_VEC_DECREMENTER + 4, 4, 0x4c000064u); /* rfi */
    CHECK_EQ(ppc_raise(&s, PPC_VEC_DECREMENTER), 1);
    CHECK_EQ(s.msr, 0);
    CHECK_EQ(ppc_run(&s, 2), 2);
    CHECK_EQ(s.pc, 0x2000);
    CHECK_EQ(s.gpr[2], 8);
    CHECK_EQ(s.msr, PPC_MSR_IR | PPC_MSR_DR | PPC_MSR_EE | PPC_MSR_FP);
}

int main(void)
{
    test_vector_constants();
    test_default_off();
    test_tlbia_clears();
    test_tlbli_sets_bit();
    test_tlbie_clears_bit();
    test_out_of_range_ignored();
    test_tlb_off_does_not_raise();
    test_tlb_on_raises_isi();
    test_tlb_on_hit_ok();
    test_reset_clears_tlb();
    test_dcmp_disabled_when_buf_zero();
    test_dcmp_structure_written();
    test_dcmp_cursor_wraps();
    test_603_data_miss_refill_and_invalidate();
    test_cross_page_data_access();
    test_603_instruction_miss();
    test_603_exception_clears_relocation();

    printf("test_tlb: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
