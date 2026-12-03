#include "cpu/ppc.h"

#include <stdio.h>
#include <stdlib.h>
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
            fprintf(stderr, "FAIL %s:%d: got %llx want %llx (%s)\n",          \
                    __FILE__, __LINE__, g, w, #got);                          \
            failures++;                                                      \
        }                                                                    \
        checks++;                                                            \
    } while (0)


/* D form: op rD,rA,imm16. */
#define D(op, rd, ra, imm)                                                    \
    ((uint32_t)((op) << 26) | ((uint32_t)(rd) << 21) |                        \
     ((uint32_t)(ra) << 16) | ((uint32_t)(imm) & 0xffffu))

/* X form: op rD,rA,rB,XO,rc (10-bit XO). */
#define X(op, rd, ra, rb, xo, rc)                                             \
    ((uint32_t)((op) << 26) | ((uint32_t)(rd) << 21) |                        \
     ((uint32_t)(ra) << 16) | ((uint32_t)(rb) << 11) |                        \
     ((uint32_t)(xo) << 1) | ((rc) & 1))

/* Rotate form: op rA,rS,sh,mb,me,rc. */
#define MD(op, ra, rs, sh, mb, me, rc)                                        \
    ((uint32_t)((op) << 26) | ((uint32_t)(rs) << 21) |                        \
     ((uint32_t)(ra) << 16) | ((uint32_t)(sh) << 11) |                        \
     ((uint32_t)(mb) << 6) | ((uint32_t)(me) << 1) | ((rc) & 1))

#define LI(rd, v)        D(0x0e, rd, 0, v)          /* addi rd,r0,v */
#define LIS(rd, v)       D(0x0f, rd, 0, v)          /* addis rd,r0,v */
#define ORI(ra, rs, v)   D(0x18, rs, ra, v)
#define ADDI(rd, ra, v)  D(0x0e, rd, ra, v)
/*
 * Immediate compares use bits 23-25 for crf. The ordinary D-form rD spans bits
 * 21-25.
 */
#define CMPI_LIKE(op, crf, ra, v)                                             \
    ((uint32_t)((op) << 26) | ((uint32_t)(crf) << 23) |                       \
     ((uint32_t)(ra) << 16) | ((uint32_t)(v) & 0xffffu))
#define CMPWI(crf, ra, v)  CMPI_LIKE(0x0b, crf, ra, v)
#define CMPLWI(crf, ra, v) CMPI_LIKE(0x0a, crf, ra, v)
#define STW(rs, d, ra)   D(0x24, rs, ra, d)
#define LWZ(rd, d, ra)   D(0x20, rd, ra, d)
#define LBZ(rd, d, ra)   D(0x22, rd, ra, d)
#define STH(rs, d, ra)   D(0x2c, rs, ra, d)
#define LHA(rd, d, ra)   D(0x2a, rd, ra, d)
#define MULLW(rd, ra, rb) X(31, rd, ra, rb, 0x0eb, 0)
#define SUBF(rd, ra, rb)  X(31, rd, ra, rb, 0x028, 0)
#define NEG(rd, ra)       X(31, rd, ra, 0, 0x068, 0)
#define CNTLZW(ra, rs)    X(31, rs, ra, 0, 0x01a, 0)
#define EXTSB(ra, rs)     X(31, rs, ra, 0, 0x3ba, 0)
#define EXTSH(ra, rs)     X(31, rs, ra, 0, 0x39a, 0)
#define SLW(ra, rs, rb)   X(31, rs, ra, rb, 0x018, 0)
#define SRW(ra, rs, rb)   X(31, rs, ra, rb, 0x218, 0)
#define SRAWI(ra, rs, sh) X(31, rs, ra, sh, 0x338, 0)
#define LWBRX(rd, ra, rb) X(31, rd, ra, rb, 0x216, 0)
#define LMW(rd, d, ra)  D(0x2e, rd, ra, d)
#define STMW(rs, d, ra) D(0x2f, rs, ra, d)
/* stwcx. requires Rc=1. */
#define DIVW(rd, ra, rb)  X(31, rd, ra, rb, 0x1eb, 0)
#define DIVWU(rd, ra, rb) X(31, rd, ra, rb, 0x1cb, 0)
#define ADDE(rd, ra, rb)  X(31, rd, ra, rb, 0x08a, 0)
#define SUBFZE(rd, ra)    X(31, rd, ra, 0, 0x0c8, 0)
#define ADDME(rd, ra)     X(31, rd, ra, 0, 0x0ea, 0)
#define ADDZE(rd, ra)     X(31, rd, ra, 0, 0x0ca, 0)
#define AND_DOT(ra, rs, rb) X(31, rs, ra, rb, 0x01c, 1)
#define XOR_(ra, rs, rb)  X(31, rs, ra, rb, 0x13c, 0)
#define NOR_(ra, rs, rb)  X(31, rs, ra, rb, 0x07c, 0)
#define MULLI(rd, ra, v)  D(0x07, rd, ra, v)
#define ADDIC_(rd, ra, v) D(0x0c, rd, ra, v)
#define SUBFIC(rd, ra, v) D(0x08, rd, ra, v)
#define STWX(rs, ra, rb)  X(31, rs, ra, rb, 0x097, 0)
#define LHZX(rd, ra, rb)  X(31, rd, ra, rb, 0x117, 0)
#define LWARX(rd, ra, rb) X(31, rd, ra, rb, 0x014, 0)
#define STWCX(rd, ra, rb) X(31, rd, ra, rb, 0x096, 1)
/*
 * mfspr/mtspr encode the high SPR bits at 11-15 and the low bits at 16-20. The
 * fields are swapped relative to the regular X macro arguments.
 */
#define MFSPR(rd, spr)                                                        \
    ((uint32_t)(0x1f << 26) | ((uint32_t)(rd) << 21) |                        \
     ((uint32_t)((spr) & 0x1f) << 16) | ((uint32_t)(((spr) >> 5) & 0x1f) << 11) | \
     (0x153u << 1))
#define MTSPR(spr, rs)                                                        \
    ((uint32_t)(0x1f << 26) | ((uint32_t)(rs) << 21) |                        \
     ((uint32_t)((spr) & 0x1f) << 16) | ((uint32_t)(((spr) >> 5) & 0x1f) << 11) | \
     (0x1d3u << 1))
#define MFLR(rd)          MFSPR(rd, PPC_SPR_LR)
#define MTLR(rs)          MTSPR(PPC_SPR_LR, rs)
#define BL(d)             ((uint32_t)(0x12 << 26) | ((uint32_t)(d) & 0x3fffffcu) | 1)
#define B(d)              ((uint32_t)(0x12 << 26) | ((uint32_t)(d) & 0x3fffffcu))

#define MEM_WORDS 1024

typedef struct {
    uint8_t mem[MEM_WORDS * 4];
} flat_mem;

static int flat_read(void *user, uint32_t ea, unsigned size, uint32_t *out)
{
    flat_mem *m = user;
    if (ea + size > sizeof(m->mem)) return -1;
    uint32_t v = 0;
    for (unsigned i = 0; i < size; i++) v = (v << 8) | m->mem[ea + i];
    *out = v;
    return 0;
}

static int flat_write_raw(void *user, uint32_t ea, unsigned size, uint32_t val)
{
    flat_mem *m = user;
    if (ea + size > sizeof(m->mem)) return -1;
    for (unsigned i = 0; i < size; i++)
        m->mem[ea + size - 1 - i] = (uint8_t)(val >> (8 * i));
    return 0;
}

static void w16be(flat_mem *m, uint32_t ea, uint16_t v)
{
    m->mem[ea]     = (uint8_t)(v >> 8);
    m->mem[ea + 1] = (uint8_t)v;
}

static uint32_t rdw(flat_mem *m, uint32_t ea)
{
    uint32_t v = 0;
    flat_read(m, ea, 4, &v);
    return v;
}

static void setup_seq(ppc_state *s, flat_mem *m, const uint32_t *insns, size_t n)
{
    memset(m, 0, sizeof(*m));
    for (size_t i = 0; i < n; i++) flat_write_raw(m, (uint32_t)(i * 4), 4, insns[i]);

    ppc_reset(s);
    s->bus.user      = m;
    s->bus.read      = flat_read;
    s->bus.write     = flat_write_raw;
    s->bus.translate = NULL;
    s->pc = 0;
}

static void test_arith(void)
{
    ppc_state s;
    flat_mem  m;

    /* li r3,7 ; subfic r3,r3,10 -> 10-7 = 3 */
    const uint32_t p1[] = { LI(3, 7), D(0x08, 3, 3, 10) };
    setup_seq(&s, &m, p1, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 3);

    const uint32_t p2[] = { LI(3, 0), D(0x08, 3, 3, 1) };
    setup_seq(&s, &m, p2, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 1);

    /* subf r3,r4,r3 = r3 - r4 */
    const uint32_t p3[] = { LI(3, 10), LI(4, 3), SUBF(3, 4, 3) };
    setup_seq(&s, &m, p3, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[3], 7);

    const uint32_t p4[] = { LI(3, 5), NEG(3, 3) };
    setup_seq(&s, &m, p4, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 0xfffffffbu);

    const uint32_t p5[] = { ORI(3, 0, 0xffff), ORI(4, 0, 0xffff), MULLW(3, 3, 4) };
    setup_seq(&s, &m, p5, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[3], 0xfffe0001u);

    const uint32_t p6[] = { LIS(3, 0x8000), LIS(4, 0x8000),
                             X(31, 3, 3, 4, 0x30a, 1) };   /* addo. r3,r3,r4 */
    setup_seq(&s, &m, p6, 3);
    ppc_run(&s, 3);
    CHECK((s.xer & PPC_XER_OV) != 0);
    CHECK((s.xer & PPC_XER_SO) != 0);
    CHECK((ppc_cr_field_get(s.cr, 0) & 1u) != 0);   /* SO is copied into CR0. */
}

static void test_arith_overflow_enable(void)
{
    const struct {
        unsigned xo;
        uint32_t a, b, result, carry_in, carry_out;
    } cases[] = {
        {0x10a, 0x7fffffffu, 1, 0x80000000u, PPC_XER_CA, PPC_XER_CA}, /* add */
        {0x00a, 0x7fffffffu, 1, 0x80000000u, PPC_XER_CA, 0},           /* addc */
        {0x08a, 0x7fffffffu, 0, 0x80000000u, PPC_XER_CA, 0},           /* adde */
        {0x0ea, 0x80000000u, 0, 0x7fffffffu, 0, PPC_XER_CA},           /* addme */
        {0x0ca, 0x7fffffffu, 0, 0x80000000u, PPC_XER_CA, 0},           /* addze */
        {0x028, 0x80000000u, 0, 0x80000000u, PPC_XER_CA, PPC_XER_CA}, /* subf */
        {0x008, 0x80000000u, 0, 0x80000000u, PPC_XER_CA, 0},           /* subfc */
        {0x088, 0x80000000u, 0, 0x80000000u, PPC_XER_CA, 0},           /* subfe */
        {0x0e8, 0x7fffffffu, 0, 0x7fffffffu, 0, PPC_XER_CA},           /* subfme */
        {0x0c8, 0x80000000u, 0, 0x80000000u, PPC_XER_CA, 0},           /* subfze */
        {0x068, 0x80000000u, 0, 0x80000000u, PPC_XER_CA, PPC_XER_CA}, /* neg */
        {0x0eb, 0x40000000u, 2, 0x80000000u, PPC_XER_CA, PPC_XER_CA}, /* mullw */
    };
    ppc_state s;
    flat_mem m;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        for (unsigned oe = 0; oe < 2; ++oe) {
            const unsigned rb = cases[i].b ? 4 : 0;
            const uint32_t insn = X(31, 3, 3, rb, cases[i].xo | (oe << 9), 1);
            setup_seq(&s, &m, &insn, 1);
            s.gpr[3] = cases[i].a;
            s.gpr[rb] = cases[i].b;
            s.xer = cases[i].carry_in;
            CHECK_EQ(ppc_step(&s), 1);
            CHECK_EQ(s.gpr[3], cases[i].result);
            CHECK_EQ(s.xer, cases[i].carry_out | (oe ? PPC_XER_SO | PPC_XER_OV : 0));
            CHECK_EQ(ppc_cr_field_get(s.cr, 0),
                     (cases[i].result & 0x80000000u ? 8u : 4u) | oe);
        }
    }

    const uint32_t insns[] = {
        X(31, 3, 3, 4, 0x10a, 1), /* add. preserves OV and SO */
        X(31, 3, 3, 4, 0x30a, 1), /* addo. clears OV and preserves SO */
    };
    setup_seq(&s, &m, insns, 2);
    s.gpr[3] = 1;
    s.gpr[4] = 2;
    s.xer = PPC_XER_CA | PPC_XER_OV | PPC_XER_SO;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.xer, PPC_XER_CA | PPC_XER_OV | PPC_XER_SO);
    CHECK_EQ(ppc_cr_field_get(s.cr, 0), 5);
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.xer, PPC_XER_CA | PPC_XER_SO);
    CHECK_EQ(ppc_cr_field_get(s.cr, 0), 5);
}

static void test_cr(void)
{
    ppc_state s;
    flat_mem  m;

    /* 5 > 1 -> GT */
    const uint32_t p[] = { LI(3, 5), CMPWI(0, 3, 1) };
    setup_seq(&s, &m, p, 2);
    ppc_run(&s, 2);
    CHECK((ppc_cr_field_get(s.cr, 0) & 4u) != 0);
    CHECK((ppc_cr_field_get(s.cr, 0) & 8u) == 0);
    CHECK((ppc_cr_field_get(s.cr, 0) & 2u) == 0);

    const uint32_t q[] = { LI(3, 5), CMPWI(0, 3, 5) };
    setup_seq(&s, &m, q, 2);
    ppc_run(&s, 2);
    CHECK((ppc_cr_field_get(s.cr, 0) & 2u) != 0);

    const uint32_t r[] = { LI(3, 0xffff), CMPWI(0, 3, 0) };
    setup_seq(&s, &m, r, 2);
    ppc_run(&s, 2);
    CHECK((ppc_cr_field_get(s.cr, 0) & 8u) != 0);

    /* cmplwi treats 0xffffffff as unsigned, so it compares greater than zero. */
    const uint32_t t[] = { LIS(3, 0xffff), ORI(3, 3, 0xffff), CMPLWI(0, 3, 0) };
    setup_seq(&s, &m, t, 3);
    ppc_run(&s, 3);
    CHECK((ppc_cr_field_get(s.cr, 0) & 4u) != 0);   /* GT */

    /* CR0[LT] occupies bit 31 of the full CR. */
    uint32_t cr = 0;
    cr = ppc_cr_field_set(cr, 0, 0x8);
    CHECK_EQ(cr, 0x80000000u);
    cr = ppc_cr_field_set(0, 7, 0x2);
    CHECK_EQ(cr, 0x00000002u);            /* CR7 occupies the low nibble. */
    CHECK_EQ(ppc_cr_field_get(0x80000000u, 0), 0x8);
}

static void test_condition_bit_logic(void)
{
    const struct { unsigned xo, truth; } cases[] = {
        {33, 1}, {129, 4}, {193, 6}, {225, 7},
        {257, 8}, {289, 9}, {417, 13}, {449, 14},
    };
    ppc_state s;
    flat_mem m;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const uint32_t program[] = {X(19, 29, 17, 24, cases[i].xo, 0)};
        for (unsigned inputs = 0; inputs < 4; inputs++) {
            setup_seq(&s, &m, program, 1);
            s.cr = ((inputs >> 1) << 14) | ((inputs & 1) << 7);
            const uint32_t expected = s.cr | (((cases[i].truth >> inputs) & 1) << 2);
            CHECK_EQ(ppc_step(&s), 1);
            CHECK_EQ(s.cr, expected);
        }
    }
    const uint32_t program[] = {X(19, 28, 16, 0, 0, 0)}; /* mcrf cr7,cr4 */
    setup_seq(&s, &m, program, 1);
    s.cr = 0x0000a000;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.cr, 0x0000a00a);
}

static void test_memory(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t p[] = { LI(3, 0x1a2b), STW(3, 16, 0), LWZ(4, 16, 0) };
    setup_seq(&s, &m, p, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[4], 0x1a2b);

    const uint32_t q[] = { LI(3, 0x1a2b), STW(3, 16, 0), LBZ(2, 16, 0) };
    setup_seq(&s, &m, q, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[2], 0x00);

    const uint32_t r[] = { LI(3, 0xffff), STH(3, 32, 0), LHA(4, 32, 0) };
    setup_seq(&s, &m, r, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[4], 0xffffffffu);

    /*
     * Use r5 as the byte-reversed load base to avoid r0's special effective-address
     * semantics.
     */
    const uint32_t t[] = { LIS(3, 0x1122), ORI(3, 3, 0x3344),
                           LI(5, 64), STW(3, 0, 5), LWBRX(4, 0, 5) };
    setup_seq(&s, &m, t, 5);
    s.gpr[5] = 64;
    ppc_run(&s, 5);
    CHECK_EQ(s.gpr[3], 0x11223344u);
    CHECK_EQ(s.gpr[4], 0x44332211u);

    const uint32_t u[] = { LWZ(3, 0x7ff0, 0) };
    setup_seq(&s, &m, u, 1);
    CHECK(ppc_step(&s) < 0);
}

static void test_rotate(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t p[] = { LI(3, 0x0abc), MD(0x15, 3, 3, 0, 20, 31, 0) };
    setup_seq(&s, &m, p, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 0xabc);

    const uint32_t q[] = { LI(3, 0x000f), MD(0x15, 3, 3, 4, 0, 27, 0) };
    setup_seq(&s, &m, q, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 0x00f0u);

    const uint32_t r[] = { LI(3, 0x0abc), MD(0x15, 3, 3, 0, 20, 31, 1) };
    setup_seq(&s, &m, r, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 0xabc);
    CHECK((ppc_cr_field_get(s.cr, 0) & 4u) != 0);

    /*
     * A zero rotate with a full mask is the identity. It must avoid an undefined
     * shift by 32.
     */
    const uint32_t t[] = { LI(3, 0x1234), MD(0x15, 3, 3, 0, 0, 31, 0) };
    setup_seq(&s, &m, t, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 0x1234);
}

static void test_shift(void)
{
    ppc_state s;
    flat_mem  m;

    /* slw 1<<4 */
    const uint32_t p[] = { LI(3, 1), LI(4, 4), SLW(3, 3, 4) };
    setup_seq(&s, &m, p, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[3], 16);

    /* srw 0x80000000>>4 */
    const uint32_t q[] = { LIS(3, 0x8000), LI(4, 4), SRW(3, 3, 4) };
    setup_seq(&s, &m, q, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[3], 0x08000000u);

    /* srawi -1>>31 == -1 */
    const uint32_t r[] = { LIS(3, 0xffff), ORI(3, 3, 0xffff),
                            SRAWI(3, 3, 31) };
    setup_seq(&s, &m, r, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[3], 0xffffffffu);
}

static void test_arithmetic_shift_carry(void)
{
    const struct { uint32_t source, count, result, carry; } cases[] = {
        {0xfffffffdu, 1, 0xfffffffeu, PPC_XER_CA},
        {0xfffffffeu, 1, 0xffffffffu, 0},
        {0xfffffffeu, 0, 0xfffffffeu, 0},
        {0x00000001u, 1, 0, 0},
        {0x80000000u, 31, 0xffffffffu, 0},
        {0x80000000u, 32, 0xffffffffu, PPC_XER_CA},
        {0x00000001u, 63, 0, 0},
        {0xfffffffeu, 64, 0xfffffffeu, 0},
    };
    ppc_state s;
    flat_mem m;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const uint32_t insns[] = {
            X(31, 3, 3, 4, 0x318, 1), /* sraw. r3,r3,r4 */
            X(31, 3, 3, cases[i].count & 31u, 0x338, 1), /* srawi. r3,r3,sh */
        };
        const unsigned forms = cases[i].count < 32 ? 2 : 1;
        for (unsigned form = 0; form < forms; ++form) {
            setup_seq(&s, &m, &insns[form], 1);
            s.xer = PPC_XER_OV | PPC_XER_SO | (cases[i].carry ^ PPC_XER_CA);
            s.gpr[3] = cases[i].source;
            s.gpr[4] = cases[i].count;
            CHECK_EQ(ppc_step(&s), 1);
            CHECK_EQ(s.gpr[3], cases[i].result);
            CHECK_EQ(s.xer, PPC_XER_OV | PPC_XER_SO | cases[i].carry);
            CHECK_EQ(ppc_cr_field_get(s.cr, 0), cases[i].result ? 9 : 3);
        }
    }
}

static void test_branch(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t p[] = { B(8), LI(3, 1), LI(3, 2) };
    setup_seq(&s, &m, p, 3);
    ppc_step(&s);
    CHECK_EQ(s.pc, 8);
    ppc_step(&s);
    CHECK_EQ(s.gpr[3], 2);

    const uint32_t q[] = { BL(8), LI(3, 1), LI(3, 2) };
    setup_seq(&s, &m, q, 3);
    ppc_step(&s);
    CHECK_EQ(s.pc, 8);
    CHECK_EQ(s.lr, 4);

    const uint32_t r[] = { LI(3, 0x14), MTLR(3), X(19, 20, 0, 0, 0x010, 0) };
    setup_seq(&s, &m, r, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.pc, 0x14);

    const uint32_t t[] = { LI(3, 0), CMPWI(0, 3, 1),        /* 0 < 1 -> LT */
                            X(16, 12, 2, 0, 0, 0) };
    setup_seq(&s, &m, t, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.pc, 12);
}

static void test_signed_branch_targets_and_link(void)
{
    ppc_state s;
    flat_mem m;
    const uint32_t insns[] = {
        B(-8) | 2u,            /* ba -8 */
        D(16, 20, 0, -14),     /* bca 20,0,-16 */
        D(16, 16, 0, -3),      /* bdnzl -4 with CTR=1 */
        D(16, 16, 0, -3),      /* bdnzl -4 with CTR=2 */
        D(16, 12, 2, 11),      /* beqla 8 with CR0[EQ]=0 */
    };
    setup_seq(&s, &m, insns, sizeof insns / sizeof insns[0]);
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.pc, 0xfffffff8u);
    s.pc = 4;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.pc, 0xfffffff0u);
    s.pc = 8;
    s.ctr = 1;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.ctr, 0);
    CHECK_EQ(s.lr, 12);
    CHECK_EQ(s.pc, 12);
    s.ctr = 2;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.ctr, 1);
    CHECK_EQ(s.lr, 16);
    CHECK_EQ(s.pc, 8);
    s.pc = 16;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.lr, 20);
    CHECK_EQ(s.pc, 20);
}

static void test_misc(void)
{
    ppc_state s;
    flat_mem  m;

    /* cntlzw 0 -> 32 */
    const uint32_t p[] = { LI(3, 0), CNTLZW(3, 3) };
    setup_seq(&s, &m, p, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 32);

    /* cntlzw 1 -> 31 */
    const uint32_t q[] = { LI(3, 1), CNTLZW(3, 3) };
    setup_seq(&s, &m, q, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 31);

    /* extsb 0xff -> 0xffffffff */
    const uint32_t r[] = { ORI(3, 0, 0xff), EXTSB(3, 3) };
    setup_seq(&s, &m, r, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 0xffffffffu);

    /* extsh 0x8000 -> 0xffff8000 */
    const uint32_t t[] = { ORI(3, 0, 0x8000), EXTSH(3, 3) };
    setup_seq(&s, &m, t, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[3], 0xffff8000u);

    CHECK_EQ(ppc_spr_of(MFLR(0)), PPC_SPR_LR);
    CHECK_EQ(ppc_spr_of(MFSPR(0, PPC_SPR_CTR)), PPC_SPR_CTR);
    CHECK_EQ(ppc_spr_of(MFSPR(0, PPC_SPR_XER)), PPC_SPR_XER);

    const uint32_t u[] = { LI(3, 0x1234), MTLR(3), MFLR(4) };
    setup_seq(&s, &m, u, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[4], 0x1234);

    ppc_reset(&s);
    CHECK_EQ(s.pc, 0xfff00100u);
    CHECK_EQ(s.gpr[3], 0);
}


/* lmw and stmw cover the kernel's r28-r31 save and restore sequence. */
static void test_multi_reg(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t p[] = {
        LI(0, 0),
        /* addi sign-extends a 16-bit immediate. Use lis/ori for larger constants. */
        LIS(28, 0x1111), ORI(28, 28, 0x1111),
        LIS(29, 0x2222), ORI(29, 29, 0x2222),
        LIS(30, 0x3333), ORI(30, 30, 0x3333),
        LIS(31, 0x4444), ORI(31, 31, 0x4444),
        STMW(28, 0x100, 0),             /* stmw r28,0x100(r0) */
    };
    setup_seq(&s, &m, p, 10);
    ppc_run(&s, 10);
    CHECK_EQ(rdw(&m, 0x100), 0x11111111);
    CHECK_EQ(rdw(&m, 0x104), 0x22222222);
    CHECK_EQ(rdw(&m, 0x108), 0x33333333);
    CHECK_EQ(rdw(&m, 0x10c), 0x44444444);

    const uint32_t q[] = {
        LI(0, 0), LI(28, 0), LI(29, 0), LI(30, 0), LI(31, 0),
        LMW(28, 0x100, 0),              /* lmw r28,0x100(r0) */
    };
    setup_seq(&s, &m, q, 6);
    /* setup_seq clears RAM, so seed it again before the load. */
    flat_write_raw(&m, 0x100, 4, 0xdeadbeef);
    flat_write_raw(&m, 0x104, 4, 0xcafebabe);
    flat_write_raw(&m, 0x108, 4, 0x12345678);
    flat_write_raw(&m, 0x10c, 4, 0x9abcdef0);
    ppc_run(&s, 6);
    CHECK_EQ(s.gpr[28], 0xdeadbeef);
    CHECK_EQ(s.gpr[29], 0xcafebabe);
    CHECK_EQ(s.gpr[30], 0x12345678);
    CHECK_EQ(s.gpr[31], 0x9abcdef0);
}

/*
 * The kernel lock sequence changes gpr[0] between lwarx and stwcx. Both treat rA=0
 * as a literal zero base or the reservation can never match.
 */
static void test_lwarx_stwcx(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t p[] = {
        LI(3, 0x200),
        LWARX(5, 0, 3),          /* lwarx r5,0,r3 */
        ADDI(0, 5, 1),
        STWCX(0, 0, 3),          /* stwcx. r0,0,r3 */
    };
    setup_seq(&s, &m, p, 4);
    flat_write_raw(&m, 0x200, 4, 7);
    ppc_run(&s, 4);
    CHECK_EQ(rdw(&m, 0x200), 8);
    /*
     * ppc_cr_field_get returns a four-bit field. Compare EQ against 0x2 within that
     * field. PPC_CR_EQ refers to the full CR.
     */
    CHECK_EQ(ppc_cr_field_get(s.cr, 0) & 0x2u, 0x2u);

    const uint32_t q[] = {
        LI(3, 0x200), LI(4, 0x300),
        LWARX(5, 0, 3),          /* reserve = 0x200 */
        STWCX(5, 0, 4),
    };
    setup_seq(&s, &m, q, sizeof q / sizeof q[0]);
    flat_write_raw(&m, 0x200, 4, 0x1111);
    flat_write_raw(&m, 0x300, 4, 0x2222);
    ppc_run(&s, sizeof q / sizeof q[0]);
    CHECK_EQ(rdw(&m, 0x300), 0x2222);
    CHECK_EQ(ppc_cr_field_get(s.cr, 0) & 0x2u, 0u);
}


/*
 * These instruction families appeared in the kernel's static scan but were absent
 * from the execution trace.
 */
static void test_div(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t a[] = { LI(3, 100), LI(4, 7), DIVW(5, 3, 4) };
    setup_seq(&s, &m, a, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[5], 14);

    /* PowerPC signed division truncates toward zero. */
    const uint32_t b[] = { LI(3, -100), LI(4, 7), DIVW(5, 3, 4) };
    setup_seq(&s, &m, b, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[5], (uint32_t)-14);

    const uint32_t c[] = { LI(3, -1), LI(4, 2), DIVWU(5, 3, 4) };
    setup_seq(&s, &m, c, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[5], 0x7fffffffu);

    /* Divide by zero leaves the destination unchanged. */
    const uint32_t d[] = { LI(3, 42), LI(4, 0), LI(5, 0x77), DIVW(5, 3, 4) };
    setup_seq(&s, &m, d, 4);
    ppc_run(&s, 4);
    CHECK_EQ(s.gpr[5], 0x77);

    const uint32_t e[] = { LI(3, 42), LI(4, 0), LI(5, 0x88), DIVWU(5, 3, 4) };
    setup_seq(&s, &m, e, 4);
    ppc_run(&s, 4);
    CHECK_EQ(s.gpr[5], 0x88);

    /* The port uses a stable result for the architecturally undefined quotient. */
    const uint32_t g[] = {
        LIS(3, 0x8000), LI(4, -1), LI(5, 0x99), DIVW(5, 3, 4)
    };
    setup_seq(&s, &m, g, 4);
    ppc_run(&s, 4);
    CHECK_EQ(s.gpr[3], 0x80000000u);
    CHECK_EQ(s.gpr[5], 0x80000000u);
    CHECK_EQ(s.xer & (PPC_XER_OV | PPC_XER_SO), 0);

    const uint32_t h[] = {
        LIS(3, 0x8000), LI(4, -1), X(31, 5, 3, 4, 0x3eb, 1),
        LI(4, 1), X(31, 6, 3, 4, 0x3eb, 1)
    };
    setup_seq(&s, &m, h, sizeof h / sizeof h[0]);
    CHECK_EQ(ppc_run(&s, 3), 3);
    CHECK_EQ(s.xer & (PPC_XER_OV | PPC_XER_SO), PPC_XER_OV | PPC_XER_SO);
    CHECK_EQ(ppc_cr_field_get(s.cr, 0) & 1, 1);
    CHECK_EQ(ppc_run(&s, 2), 2);
    CHECK_EQ(s.xer & (PPC_XER_OV | PPC_XER_SO), PPC_XER_SO);
    CHECK_EQ(s.gpr[6], 0x80000000u);

    const uint32_t i[] = { LI(3, 42), LI(4, 0), X(31, 5, 3, 4, 0x3cb, 0) };
    setup_seq(&s, &m, i, sizeof i / sizeof i[0]);
    CHECK_EQ(ppc_run(&s, 3), 3);
    CHECK_EQ(s.xer & (PPC_XER_OV | PPC_XER_SO), PPC_XER_OV | PPC_XER_SO);
}

static void test_carry_chain(void)
{
    ppc_state s;
    flat_mem  m;

    /* addic sets CA and adde consumes it for multiword addition. */
    const uint32_t a[] = {
        LI(3, 0), ADDIC_(3, 3, -1),      /* 0 + (-1) -> CA=0 */
        LI(4, 5), LI(5, 7), ADDE(6, 4, 5),  /* 5 + 7 + CA(0) = 12 */
    };
    setup_seq(&s, &m, a, 5);
    ppc_run(&s, 5);
    CHECK_EQ(s.gpr[6], 12);

    /* subfze: rD = ~rA + CA */
    const uint32_t b[] = {
        LI(3, 0), ADDIC_(3, 3, -1),   /* CA=0 */
        LI(4, 9), SUBFZE(5, 4),
    };
    setup_seq(&s, &m, b, 4);
    ppc_run(&s, 4);
    CHECK_EQ(s.gpr[5], (uint32_t)~9u);

    /* addme / addze */
    const uint32_t c[] = { LI(3, 0), ADDIC_(3, 3, -1), LI(4, 10), ADDME(5, 4) };
    setup_seq(&s, &m, c, 4);
    ppc_run(&s, 4);
    CHECK_EQ(s.gpr[5], 9);        /* 10 + (-1) + CA(0) */

    const uint32_t d[] = { LI(3, 0), ADDIC_(3, 3, -1), LI(4, 10), ADDZE(5, 4) };
    setup_seq(&s, &m, d, 4);
    ppc_run(&s, 4);
    CHECK_EQ(s.gpr[5], 10);       /* 10 + CA(0) */

    const uint32_t e[] = { LI(3, 5), SUBFIC(4, 3, 2) };
    setup_seq(&s, &m, e, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[4], (uint32_t)-3);   /* 2 - 5 */
}

static void test_logic_imm(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t a[] = { LI(3, 0), ORI(3, 3, 0xf0f0), LI(4, 0), ORI(4, 4, 0xff00),
                            AND_DOT(5, 3, 4) };
    setup_seq(&s, &m, a, 5);
    ppc_run(&s, 5);
    CHECK_EQ(s.gpr[5], 0xf000);
    CHECK_EQ(ppc_cr_field_get(s.cr, 0) & 0x4u, 0x4u);   /* 0xf000 > 0 -> GT */

    /* xor / nor */
    const uint32_t b[] = { LI(3, 0), ORI(3, 3, 0xff00), LI(4, 0), ORI(4, 4, 0x0ff0),
                            XOR_(5, 3, 4) };
    setup_seq(&s, &m, b, 5);
    ppc_run(&s, 5);
    CHECK_EQ(s.gpr[5], 0xf0f0);

    const uint32_t c[] = { LI(3, 0), LI(4, 0), NOR_(5, 3, 4) };
    setup_seq(&s, &m, c, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[5], 0xffffffffu);

    /* mulli */
    const uint32_t d[] = { LI(3, 1000), MULLI(4, 3, 12) };
    setup_seq(&s, &m, d, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.gpr[4], 12000);
}

static void test_indexed(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t a[] = {
        LI(3, 0x100), LI(4, 4),
        LI(5, 0), ORI(5, 5, 0x1234),
        STWX(5, 3, 4),        /* [0x104] = 0x1234 */
        LHZX(6, 3, 4),
    };
    setup_seq(&s, &m, a, 6);
    ppc_run(&s, 6);
    CHECK_EQ(rdw(&m, 0x104), 0x1234);
    CHECK_EQ(s.gpr[6], 0x0000);

    const uint32_t b[] = {
        LI(3, 0x100), LI(4, 6),
        LI(5, 0), ORI(5, 5, 0x1234), STWX(5, 3, 4),   /* [0x106]=00 00 12 34 */
        LHZX(6, 3, 4),
    };
    setup_seq(&s, &m, b, 6);
    ppc_run(&s, 6);
    CHECK_EQ(s.gpr[6], 0x0000);

    /* Seed the low halfword address directly to exercise a nonzero lhzx result. */
    const uint32_t c[] = {
        LI(3, 0x104), LI(4, 2),
        LHZX(6, 3, 4),
    };
    setup_seq(&s, &m, c, 3);
    w16be(&m, 0x106, 0x1234);
    ppc_run(&s, 3);
    CHECK_EQ(s.gpr[6], 0x1234);
}


/*
 * The kernel builds each 4 KiB mapping via tlbli (0x7c001a64 at 0x54e20). Missing
 * that opcode halted the MMU setup.
 */
static void test_tlb_ops(void)
{
    ppc_state s;
    flat_mem  m;

    const uint32_t p[] = {
        X(31, 0, 0, 3, 0x132, 0),   /* tlbli  r3  */
        X(31, 0, 0, 3, 0x112, 0),   /* tlbld  r3  */
        X(31, 0, 0, 3, 0x3d2, 0),   /* The kernel uses this 603 TLB encoding. */
        X(31, 0, 0, 0, 0x3f2, 0),   /* tlbia       */
        X(31, 0, 0, 3, 0x044, 0),   /* tlbie  r3   */
        X(31, 0, 0, 0, 0x286, 0),   /* tlbsync     */
        LI(3, 0x1234)
    };
    setup_seq(&s, &m, p, 7);
    ppc_run(&s, 7);

    /* tlbsync does not increment the counter. */
    CHECK_EQ(s.tlb_ops, 5);
    CHECK_EQ(s.gpr[3], 0x1234);

    const uint32_t q[] = { 0x7c001a64u, LI(3, 0x55) };
    setup_seq(&s, &m, q, 2);
    ppc_run(&s, 2);
    CHECK_EQ(s.tlb_ops, 1);
    CHECK_EQ(s.gpr[3], 0x55);

    /*
     * The kernel uses XO 0x132 at 0x54e20 and 0x54f6c, XO 0x3d2 at 0x53fe4,
     * 0x540f4, 0x541b4 and 0x542c8, and XO 0x3f2 at 0x53ee8. The sequence covers
     * the end of the ISI handler at 0x53f9c.
     */
    const uint32_t r[] = { 0x7c0007a4u, 0x7c0007e4u, LI(3, 0x77) };
    setup_seq(&s, &m, r, 3);
    ppc_run(&s, 3);
    CHECK_EQ(s.tlb_ops, 2);
    CHECK_EQ(s.gpr[3], 0x77);
}

static void test_byte_reversed_indexed(void)
{
    ppc_state s;
    flat_mem m;
    const uint32_t program[] = {
        X(31, 3, 0, 4, 0x296, 0), /* stwbrx */
        X(31, 5, 0, 4, 0x216, 0), /* lwbrx */
        X(31, 3, 0, 6, 0x396, 0), /* sthbrx */
        X(31, 7, 0, 6, 0x316, 0), /* lhbrx */
    };
    setup_seq(&s, &m, program, 4);
    s.gpr[0] = 0x200;
    s.gpr[3] = 0x12345678u;
    s.gpr[4] = 0x100;
    s.gpr[6] = 0x104;
    CHECK_EQ(ppc_run(&s, 4), 4);
    CHECK_EQ(rdw(&m, 0x100), 0x78563412u);
    CHECK_EQ(rdw(&m, 0x104), 0x78560000u);
    CHECK_EQ(s.gpr[5], 0x12345678u);
    CHECK_EQ(s.gpr[7], 0x5678);
}

static void test_segment_registers(void)
{
    ppc_state s;
    flat_mem m;
    const uint32_t program[] = {
        X(31, 3, 9, 0, 210, 0),   /* mtsr 9,r3 */
        X(31, 4, 9, 0, 595, 0),   /* mfsr r4,9 */
        X(31, 5, 0, 7, 242, 0),   /* mtsrin r5,r7 */
        X(31, 6, 0, 7, 659, 0),   /* mfsrin r6,r7 */
    };
    setup_seq(&s, &m, program, 4);
    s.gpr[3] = 0x01234567u;
    s.gpr[5] = 0x40987654u;
    s.gpr[7] = 0xb1234562u;
    CHECK_EQ(ppc_run(&s, 4), 4);
    CHECK_EQ(s.sr[9], 0x01234567u);
    CHECK_EQ(s.sr[11], 0x40987654u);
    CHECK_EQ(s.sr[2], 0);
    CHECK_EQ(s.gpr[4], 0x01234567u);
    CHECK_EQ(s.gpr[6], 0x40987654u);
}

static void test_bat_access(void)
{
    ppc_state s;
    flat_mem m;
    const uint32_t program[] = { LWZ(3, 0, 4), STW(5, 4, 4), LWZ(6, 4, 4) };
    setup_seq(&s, &m, program, 3);
    s.spr[528] = 0x60000002u;    /* IBAT0, 128 KiB supervisor block */
    s.spr[529] = 2;
    s.spr[536] = 0x70000002u;    /* DBAT0, different effective block */
    s.spr[537] = 2;
    s.msr = PPC_MSR_IR | PPC_MSR_DR;
    s.pc = 0x60000000u;
    s.gpr[4] = 0x70000100u;
    s.gpr[5] = 0x87654321u;
    flat_write_raw(&m, 0x100, 4, 0x12345678u);
    CHECK_EQ(ppc_run(&s, 3), 3);
    CHECK_EQ(s.gpr[3], 0x12345678u);
    CHECK_EQ(s.gpr[6], 0x87654321u);
    CHECK_EQ(rdw(&m, 0x104), 0x87654321u);
    CHECK_EQ(s.pc, 0x6000000cu);
}

static void test_bat_write_protection(void)
{
    ppc_state s;
    flat_mem m;
    const uint32_t program[] = { D(0x25, 3, 4, 4) };  /* stwu r3,4(r4) */
    setup_seq(&s, &m, program, 1);
    s.spr[536] = 0x70000001u;    /* DBAT0 user-valid, read-only */
    s.spr[537] = 1;
    s.msr = PPC_MSR_PR | PPC_MSR_DR | PPC_MSR_EE;
    s.gpr[3] = 0x12345678u;
    s.gpr[4] = 0x70000100u;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.pc, 0x300u);
    CHECK_EQ(s.srr0, 0);
    CHECK_EQ(s.dar, 0x70000104u);
    CHECK_EQ(s.dsisr, 0x0a000000u);
    CHECK_EQ(s.msr, 0);
    CHECK_EQ(s.gpr[4], 0x70000100u);
    CHECK_EQ(rdw(&m, 0x104), 0);
}

static void test_trap_word(void)
{
    /* Captured Win32 SRR0/SRR1 for the same signed and unsigned comparisons. */
    static const struct { uint32_t instruction; int taken; } cases[] = {
        {D(3, 16, 6, 1), 1}, {D(3, 2, 6, 1), 0}, {D(3, 1, 6, 1), 1},
        {X(31, 4, 7, 7, 4, 0), 1}, {X(31, 8, 6, 7, 4, 0), 0},
        {X(31, 2, 6, 7, 4, 0), 0}, {D(3, 4, 6, -1), 1},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        ppc_state cpu;
        flat_mem memory;
        setup_seq(&cpu, &memory, &cases[i].instruction, 1);
        cpu.pc = 0x2004;
        cpu.msr = PPC_MSR_IP | PPC_MSR_ME | PPC_MSR_EE;
        cpu.gpr[6] = UINT32_MAX;
        cpu.gpr[7] = 1;
        CHECK_EQ(ppc_execute(&cpu, cases[i].instruction), 1);
        if (cases[i].taken) {
            CHECK_EQ(cpu.pc, 0xfff00700u);
            CHECK_EQ(cpu.srr0, 0x2000);
            CHECK_EQ(cpu.srr1, 0x29040u);
            CHECK_EQ(cpu.msr, PPC_MSR_IP | PPC_MSR_ME);
        } else {
            CHECK_EQ(cpu.pc, 0x2004);
        }
    }
}

static void test_dcbz(void)
{
    ppc_state s;
    flat_mem m;
    const uint32_t program[] = {
        X(31, 0, 0, 4, 0x3f6, 0), /* dcbz 0,r4 */
        X(31, 0, 6, 4, 0x3f6, 0), /* dcbz r6,r4 */
        X(31, 0, 6, 4, 0x3f6, 0),
    };
    setup_seq(&s, &m, program, sizeof program / sizeof program[0]);
    memset(m.mem + 0x41c, 0xa5, 0x88);
    s.gpr[0] = 0x80;
    s.gpr[4] = 0x427;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(rdw(&m, 0x41c), 0xa5a5a5a5u);
    for (uint32_t pa = 0x420; pa < 0x440; pa += 4) CHECK_EQ(rdw(&m, pa), 0);
    CHECK_EQ(rdw(&m, 0x440), 0xa5a5a5a5u);

    s.spr[536] = 0x70000002u;  /* DBAT0 maps supervisor addresses to RAM. */
    s.spr[537] = 2;
    s.msr = PPC_MSR_DR;
    s.gpr[6] = 0x70000000u;
    s.gpr[4] = 0x463;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(rdw(&m, 0x45c), 0xa5a5a5a5u);
    for (uint32_t pa = 0x460; pa < 0x480; pa += 4) CHECK_EQ(rdw(&m, pa), 0);
    CHECK_EQ(rdw(&m, 0x480), 0xa5a5a5a5u);

    s.spr[537] = 1;             /* Read-only. */
    s.gpr[4] = 0x48f;
    CHECK_EQ(ppc_step(&s), 1);
    CHECK_EQ(s.pc, 0x300u);
    CHECK_EQ(s.srr0, 8);
    CHECK_EQ(s.dar, 0x70000480u);
    CHECK_EQ(s.dsisr, 0x0a000000u);
    for (uint32_t pa = 0x480; pa < 0x4a4; pa += 4)
        CHECK_EQ(rdw(&m, pa), 0xa5a5a5a5u);
}

static void test_indexed_update(void)
{
    ppc_state s;
    flat_mem m;
    const uint32_t program[] = {
        X(31, 3, 4, 5, 183, 0), /* stwux r3,r4,r5 */
        X(31, 6, 7, 5, 55, 0),  /* lwzux r6,r7,r5 */
        X(31, 3, 0, 8, 151, 0), /* stwx r3,0,r8 */
    };
    setup_seq(&s, &m, program, 3);
    s.gpr[0] = 0x80;
    s.gpr[3] = 0x12345678;
    s.gpr[4] = s.gpr[7] = 0x100;
    s.gpr[5] = 4;
    s.gpr[8] = 0x108;
    CHECK_EQ(ppc_run(&s, 3), 3);
    CHECK_EQ(s.gpr[4], 0x104);
    CHECK_EQ(s.gpr[7], 0x104);
    CHECK_EQ(s.gpr[6], 0x12345678);
    CHECK_EQ(rdw(&m, 0x108), 0x12345678);
}

static void test_floating_point_arithmetic(void)
{
    ppc_state s;
    flat_mem m;
    const uint32_t program[] = {
        D(0x30, 1, 0, 0x100),      /* lfs f1,0x100(0) */
        X(31, 2, 0, 7, 535, 0),    /* lfsx f2,0,r7 */
        X(59, 3, 1, 2, 20, 0),     /* fsubs f3,f1,f2 */
        X(63, 4, 3, 2, 21, 0),     /* fadd f4,f3,f2 */
        X(63, 8, 4, 1, 0, 0),      /* fcmpu cr2,f4,f1 */
        X(31, 3, 8, 9, 695, 0),    /* stfsux f3,r8,r9 */
        X(63, 5, 0, 3, 15, 0),     /* fctiwz f5,f3 */
        D(0x36, 5, 0, 0x110),      /* stfd f5,0x110(0) */
    };
    setup_seq(&s, &m, program, sizeof program / sizeof program[0]);
    s.msr |= PPC_MSR_FP;
    s.gpr[7] = 0x104;
    s.gpr[8] = 0x104;
    s.gpr[9] = 4;
    flat_write_raw(&m, 0x100, 4, 0x40700000u); /* 3.75 */
    flat_write_raw(&m, 0x104, 4, 0x3fa00000u); /* 1.25 */
    CHECK_EQ(ppc_run(&s, 8), 8);
    CHECK_EQ(s.fpr[1], UINT64_C(0x400e000000000000));
    CHECK_EQ(rdw(&m, 0x108), 0x40200000u);
    CHECK_EQ(s.gpr[8], 0x108);
    CHECK_EQ(ppc_cr_field_get(s.cr, 2), 2);
    CHECK_EQ(rdw(&m, 0x114), 2);
}

static void test_floating_point_estimates(void)
{
    static const struct {
        uint64_t value, reciprocal, reciprocal_root;
        uint32_t reciprocal_status, root_status;
    } cases[] = {
        {0x4008000000000000ull, 0x3fd5555560000000ull, 0x3fe279a74590331dull, 0x4000, 0x4000},
        {0xc010000000000000ull, 0xbfd0000000000000ull, 0xfff8000000000000ull, 0x8000, 0xa0011200},
        {0x0000000000000000ull, 0x7ff0000000000000ull, 0x7ff0000000000000ull, 0x84005000, 0x84005000},
        {0x8000000000000000ull, 0xfff0000000000000ull, 0xfff0000000000000ull, 0x84009000, 0x84009000},
        {0x7ff0000000000000ull, 0, 0, 0x2000, 0x2000},
        {0x7ff8000000000000ull, 0x7ff8000000000000ull, 0x7ff8000000000000ull, 0x11000, 0x11000},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        ppc_state s;
        flat_mem memory;
        const uint32_t program[] = {X(59, 2, 0, 1, 24, 1), X(63, 2, 0, 1, 26, 1),
                                    X(63, 3, 0, 0, 0x247, 0)};
        setup_seq(&s, &memory, program, sizeof program / sizeof program[0]);
        s.fpr[1] = cases[i].value;
        CHECK_EQ(ppc_step(&s), 1);
        CHECK_EQ(s.fpr[2], cases[i].reciprocal);
        CHECK_EQ(s.fpscr, cases[i].reciprocal_status);
        CHECK_EQ(ppc_cr_field_get(s.cr, 1), s.fpscr >> 28);
        s.fpscr = 0;
        CHECK_EQ(ppc_step(&s), 1);
        CHECK_EQ(s.fpr[2], cases[i].reciprocal_root);
        CHECK_EQ(s.fpscr, cases[i].root_status);
        CHECK_EQ(ppc_cr_field_get(s.cr, 1), s.fpscr >> 28);
        CHECK_EQ(ppc_step(&s), 1);
        CHECK_EQ(s.fpr[3], UINT64_C(0xfff8000000000000) | cases[i].root_status);
    }
}

static void test_fpscr_fields(void)
{
    static const uint32_t instructions[] = {
        X(63, 3, 0, 0, 38, 1), X(63, 3, 0, 0, 70, 1),
        X(63, 28, 0, 0, 134, 1) | 3u << 12, X(63, 8, 0, 0, 134, 1) | 15u << 12,
        X(63, 8, 8, 0, 64, 0), X(63, 0, 0, 0, 711, 0) | 255u << 17,
        X(63, 5, 0, 0, 38, 1), X(63, 24, 0, 0, 134, 1) | 1u << 12,
        X(63, 12, 4, 0, 64, 0),
    };
    static const uint32_t fpscr[] = {0x90000000, 0x80000000, 0x80000003, 0xa0f00003,
                                     0x80000003, 0, 0x84000000, 0xc4000010, 0x80000010};
    static const uint32_t cr[] = {0x09000000, 0x08000000, 0x08000000, 0x0a000000,
                                  0x0af00000, 0x0af00000, 0x08f00000, 0x0cf00000, 0x0cf40000};
    ppc_state cpu;
    flat_mem memory;
    setup_seq(&cpu, &memory, instructions, sizeof instructions / sizeof instructions[0]);
    for (size_t i = 0; i < sizeof instructions / sizeof instructions[0]; ++i) {
        CHECK_EQ(ppc_step(&cpu), 1);
        CHECK_EQ(cpu.fpscr, fpscr[i]);
        CHECK_EQ(cpu.cr, cr[i]);
    }
}

static void test_timebase_supervisor_reads(void)
{
    const uint32_t instructions[] = {MFSPR(3, 284), MFSPR(4, 285)};
    ppc_state cpu;
    flat_mem memory;
    setup_seq(&cpu, &memory, instructions, 2);
    cpu.tb_ticks = UINT64_C(0x123456789abcdef0);
    CHECK_EQ(ppc_execute(&cpu, instructions[0]), 1);
    CHECK_EQ(ppc_execute(&cpu, instructions[1]), 1);
    CHECK_EQ(cpu.gpr[3], 0x9abcdef0u);
    CHECK_EQ(cpu.gpr[4], 0x12345678u);
}

int main(void)
{
    test_arith();
    test_arith_overflow_enable();
    test_cr();
    test_condition_bit_logic();
    test_memory();
    test_rotate();
    test_shift();
    test_arithmetic_shift_carry();
    test_branch();
    test_signed_branch_targets_and_link();
    test_misc();
    test_timebase_supervisor_reads();
    test_multi_reg();
    test_lwarx_stwcx();
    test_div();
    test_carry_chain();
    test_logic_imm();
    test_indexed();
    test_indexed_update();
    test_tlb_ops();
    test_byte_reversed_indexed();
    test_segment_registers();
    test_bat_access();
    test_bat_write_protection();
    test_dcbz();
    test_trap_word();
    test_floating_point_arithmetic();
    test_floating_point_estimates();
    test_fpscr_fields();

    if (failures) {
        fprintf(stderr, "test_cpu: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_cpu: all %d checks passed\n", checks);
    return 0;
}
