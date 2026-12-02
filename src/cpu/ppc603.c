#include "cpu/ppc.h"

#include <math.h>
#include <string.h>

unsigned ppc_cr_field_get(uint32_t cr, unsigned n)
{
    return (cr >> (28 - n * 4)) & 0xfu;
}

uint32_t ppc_cr_field_set(uint32_t cr, unsigned n, unsigned val)
{
    const unsigned shift = 28 - n * 4;
    cr &= ~(0xfu << shift);
    cr |= (uint32_t)(val & 0xfu) << shift;
    return cr;
}

unsigned ppc_spr_of(uint32_t insn)
{
    /* SPR operands encode the high five bits at bits 11–15 and the low five
     * at bits 16–20. */
    return (((insn >> 11) & 0x1f) << 5) | ((insn >> 16) & 0x1f);
}

/* TLB miss handlers use a bank of temporary r0–r3 registers. */
static void gpr_bank_swap(ppc_state *s, uint32_t new_msr)
{
    if (((s->msr ^ new_msr) & PPC_MSR_TGPR) == 0) return;
    for (unsigned i = 0; i < 4; i++) {
        const uint32_t saved = s->gpr[i];
        s->gpr[i] = s->gpr_bank[i];
        s->gpr_bank[i] = saved;
    }
}

static unsigned cr_from_cmpl(uint32_t a, uint32_t b, uint32_t xer)
{
    unsigned f = 0;
    if (a < b) f |= 8u;
    if (a > b) f |= 4u;
    if (a == b) f |= 2u;
    if (xer & PPC_XER_SO) f |= 1u;
    return f;
}

/* Copy XER[SO] into the comparison result. */
static unsigned cr_from_cmp(int32_t a, int32_t b, uint32_t xer)
{
    unsigned f = 0;
    if (a < b) f |= 8u;
    if (a > b) f |= 4u;
    if (a == b) f |= 2u;
    if (xer & PPC_XER_SO) f |= 1u;
    return f;
}

/* A zero rotation avoids shifting by the full word width. */
static uint32_t rotl32(uint32_t v, unsigned sh)
{
    sh &= 31;
    return sh ? (v << sh) | (v >> (32 - sh)) : v;
}

/* The rotate-mask endpoints are inclusive and may wrap past bit 31. */
static uint32_t mask_mb_me(unsigned mb, unsigned me)
{
    uint32_t m = 0;
    unsigned i = mb;
    for (;;) {
        m |= 1u << (31 - i);
        if (i == me) break;
        i = (i + 1) & 31;
    }
    return m;
}

/* Each bit covers a 4 KiB page, starting at tlb_ea_base with bit 31.
 * Only the legacy bitmap model uses these bits to decide when to fault. */
static void tlb_page_set(ppc_state *s, uint32_t ea)
{
    const uint32_t off = ea - s->tlb_ea_base;
    if (off >= 32u * 4096u) return;
    s->tlb_bitmap |= 1u << (31u - (off >> 12));
}

static void tlb_page_clear(ppc_state *s, uint32_t ea)
{
    const uint32_t off = ea - s->tlb_ea_base;
    if (off >= 32u * 4096u) return;
    s->tlb_bitmap &= ~(1u << (31u - (off >> 12)));
}

/* A storage exception has already redirected PC. Stop this instruction
 * without advancing PC again. Other bus errors use the failure path. */
#define PPC_RD_FAULT (-2)

static int mmu_page_ok(ppc_state *s, uint32_t ea)
{
    const uint32_t pg = ea >> 12;
    for (int i = 0; i < s->mmu_count; i++)
        if (s->mmu_page[i] == pg) return 1;
    return 0;
}

static void mmu_page_claim(ppc_state *s, uint32_t ea)
{
    const uint32_t pg = ea >> 12;
    if (mmu_page_ok(s, ea)) return;
    if (s->mmu_count >= (int)PPC_MMU_PAGES) return;
    s->mmu_page[s->mmu_count++] = pg;
}

/* The legacy model only faults in the kernel's 0xfc000000–0xfc007fff window.
 * BeOS touches this range to trigger software mappings for both CPUs. Keep
 * the exception stack at 0xfc008000 and above accessible. An all-ones read
 * can come from mapped RAM, so it cannot identify an unmapped address. */
static int mmu_unmapped_window(ppc_state *s, uint32_t ea)
{
    if (mmu_page_ok(s, ea)) return 0;

    if (ea >= 0xfc000000u && ea < 0xfc008000u) return 1;

    return 0;
}

static int mmu_check_data(ppc_state *s, uint32_t ea)
{
    if (!s->mmu_fault_on) return 0;
    if (!mmu_unmapped_window(s, ea)) return 0;
    s->dar   = ea;
    s->dsisr = 0x42000000u;
    s->tlb_dmiss = ea;
    s->tlb_imiss = ea;
    ppc_tlb_prepare_dcmp(s, ea, (ea & 0xfffff000u) | 0x10u);
    s->mmu_dsi++;
    /* Mark the page before raising the fault so the legacy handler can retry it. */
    mmu_page_claim(s, ea);
    ppc_raise(s, PPC_VEC_DSI);
    return 1;
}

/* BAT hits take precedence over segment/page translation. */
static int bat_lookup(const ppc_state *s, uint32_t ea, int instruction,
                      uint32_t *physical, uint32_t *attributes)
{
    const unsigned first = instruction ? PPC_SPR_IBAT0U : PPC_SPR_DBAT0U;
    const uint32_t valid = (s->msr & PPC_MSR_PR) ? 1u : 2u;
    for (unsigned i = first; i < first + 8; i += 2) {
        const uint32_t upper = s->spr[i];
        if (!(upper & valid)) continue;
        const uint32_t offset_mask = ((upper & 0x1ffcu) << 15) | 0x1ffffu;
        if (((ea ^ upper) & ~offset_mask) != 0) continue;
        const uint32_t lower = s->spr[i + 1];
        *physical = (lower & ~offset_mask) | (ea & offset_mask);
        *attributes = lower;
        return 1;
    }
    return 0;
}

/* Synchronous storage exceptions save the faulting instruction address.
 * Exception entry clears relocation and selects the prefix
 * from MSR[IP]. The guest's storage handlers save their own registers. */
static void storage_exception(ppc_state *s, uint32_t pc, uint32_t vector,
                              uint32_t cause)
{
    const uint32_t msr = s->msr;
    s->idle_branch = 0;
    s->srr0 = pc;
    s->srr1 = (msr & 0xffffu) | cause;
    const uint32_t new_msr = (msr & (PPC_MSR_IP | PPC_MSR_ME | PPC_MSR_ILE)) |
             ((msr & PPC_MSR_ILE) ? PPC_MSR_LE : 0);
    gpr_bank_swap(s, new_msr);
    s->msr = new_msr;
    s->pc = ((msr & PPC_MSR_IP) ? 0xfff00000u : 0u) | vector;
}

static void trap_word(ppc_state *s, unsigned options, uint32_t left, uint32_t right)
{
    if (((options & 16) && (int32_t)left < (int32_t)right) ||
        ((options & 8) && (int32_t)left > (int32_t)right) ||
        ((options & 4) && left == right) ||
        ((options & 2) && left < right) || ((options & 1) && left > right))
        storage_exception(s, s->pc - 4, PPC_VEC_PROGRAM, 0x00020000u);
}

static uint32_t tlb_compare(uint32_t ea, uint32_t sr)
{
    return 0x80000000u | ((sr & 0x00ffffffu) << 7) | ((ea >> 22) & 0x3fu);
}

static unsigned tlb_set(uint32_t ea)
{
    return (ea >> 12) & (PPC_TLB_SETS - 1);
}

static void tlb_refill(ppc_state *s, uint32_t ea, int instruction)
{
    const unsigned set = tlb_set(ea), way = (s->srr1 >> 17) & 1u;
    s->tlb[instruction][set][way].compare = instruction ? s->tlb_icmp : s->tlb_dcmp;
    s->tlb[instruction][set][way].effective_page = ea & 0xfffff000u;
    s->tlb[instruction][set][way].rpa = s->spr[PPC_SPR_RPA];
    s->tlb_next_way[instruction][set] = way ^ 1u;
}

static int page_fault(ppc_state *s, uint32_t ea, int instruction, int store, uint32_t cause)
{
    if (!instruction) {
        s->dar = ea;
        s->dsisr = cause | (store ? 0x02000000u : 0);
    }
    storage_exception(s, instruction ? s->pc : s->pc - 4,
                      instruction ? 0x400 : 0x300, instruction ? cause : 0);
    return PPC_RD_FAULT;
}

/* Report a resident page, a miss, or the storage fault's SRR1/DSISR cause.
 * Both speculative probes and real accesses use the same permission checks. */
static uint32_t resident_page(const ppc_state *s, uint32_t ea, int instruction,
                              int store, unsigned *way_out, uint32_t *pa)
{
    const uint32_t sr = s->sr[ea >> 28];
    if (sr & 0x80000000u)
        return instruction ? 0x10000000u : 0x04000000u;
    if (instruction && (sr & 0x10000000u)) return 0x10000000u;

    const unsigned set = tlb_set(ea);
    const uint32_t compare = tlb_compare(ea, sr);
    const int key = (sr & ((s->msr & PPC_MSR_PR) ? 0x20000000u : 0x40000000u)) != 0;
    *way_out = s->tlb_next_way[instruction][set];
    for (unsigned way = 0; way < 2; way++) {
        if ((s->tlb[instruction][set][way].compare & ~0x40u) != compare ||
            s->tlb[instruction][set][way].effective_page != (ea & 0xfffff000u)) continue;
        const uint32_t rpa = s->tlb[instruction][set][way].rpa;
        const unsigned protection = rpa & 3u;
        if ((key && protection == 0) || (store && (protection == 3 || (key && protection == 1))))
            return 0x08000000u;
        if (instruction && (rpa & 8u)) return 0x10000000u;
        *way_out = way;
        if (store && !(rpa & 0x80u)) break;
        *pa = (rpa & 0xfffff000u) | (ea & 0xfffu);
        return 1;
    }
    return 0;
}

int ppc_address_resident(const ppc_state *s, uint32_t ea, int instruction,
                         int store, uint32_t *physical)
{
    if (instruction && s->bus.translate) return 0;
    *physical = ea;
    if (!(s->msr & (instruction ? PPC_MSR_IR : PPC_MSR_DR))) return 1;

    uint32_t attr;
    if (bat_lookup(s, ea, instruction, physical, &attr))
        return (attr & 3u) && (!instruction || !(attr & 8u)) &&
               (!store || (attr & 3u) == 2);

    unsigned way;
    if (s->mmu_603) return resident_page(s, ea, instruction, store, &way, physical) == 1;
    /* The optional legacy fault models still need the ordinary access path. */
    return !s->mmu_fault_on && (!instruction || !s->tlb_model_on);
}

static int page_address(ppc_state *s, uint32_t ea, int instruction, int store, uint32_t *pa)
{
    unsigned refill_way;
    const uint32_t hit = resident_page(s, ea, instruction, store, &refill_way, pa);
    if (hit == 1) {
        s->tlb_next_way[instruction][tlb_set(ea)] = refill_way ^ 1u;
        return 0;
    }
    if (hit != 0) return page_fault(s, ea, instruction, store, hit);

    const uint32_t sr = s->sr[ea >> 28];
    const uint32_t compare = tlb_compare(ea, sr);
    const int key = (sr & ((s->msr & PPC_MSR_PR) ? 0x20000000u : 0x40000000u)) != 0;
    const uint32_t sdr1 = s->spr[PPC_SPR_SDR1];
    const uint32_t hash = ((ea >> 12) & 0xffffu) ^ (sr & 0x00ffffffu);
    const uint32_t mask = ((sdr1 & 0x1ffu) << 10) | 0x3ffu;
    s->tlb_hash1 = (sdr1 & 0xffff0000u) | ((hash & mask) << 6);
    s->tlb_hash2 = (sdr1 & 0xffff0000u) | ((~hash & mask) << 6);
    if (instruction) {
        s->tlb_imiss = ea;
        s->tlb_icmp = compare;
    } else {
        s->tlb_dmiss = ea;
        s->tlb_dcmp = compare;
    }
    const uint32_t cause = (s->cr & 0xf0000000u) | (key ? 0x80000u : 0) |
                           ((uint32_t)refill_way << 17) |
                           (instruction ? 0x40000u : 0) | (store ? 0x10000u : 0);
    const uint32_t vector = instruction ? 0x1000u : (store ? 0x1200u : 0x1100u);
    storage_exception(s, instruction ? s->pc : s->pc - 4, vector, cause);
    const uint32_t new_msr = s->msr | PPC_MSR_TGPR;
    gpr_bank_swap(s, new_msr);
    s->msr = new_msr;
    return PPC_RD_FAULT;
}

static int data_address(ppc_state *s, uint32_t ea, int store, uint32_t *pa)
{
    *pa = ea;
    if (!(s->msr & PPC_MSR_DR)) return 0;
    uint32_t attr;
    if (bat_lookup(s, ea, 0, pa, &attr)) {
        const uint32_t protection = attr & 3u;
        if (protection != 0 && (!store || protection == 2)) return 0;
        s->dar = ea;
        s->dsisr = 0x08000000u | (store ? 0x02000000u : 0u);
        storage_exception(s, s->pc - 4, 0x300, 0);
        return PPC_RD_FAULT;
    }
    if (s->mmu_603) return page_address(s, ea, 0, store, pa);
    /* Legacy page experiments use the identity fallback. */
    if (mmu_check_data(s, ea)) return PPC_RD_FAULT;
    return 0;
}

/* Split scalar transfers only at an effective page boundary. Each page may
 * map to a different frame, including on either side of a BAT boundary. */
static unsigned bytes_to_page_end(uint32_t ea)
{
    return 0x1000u - (ea & 0xfffu);
}

static int rd(ppc_state *s, uint32_t ea, unsigned size, uint32_t *out)
{
    uint32_t pa;
    int status = data_address(s, ea, 0, &pa);
    if (status) return status;
    if (size <= bytes_to_page_end(ea)) {
        status = s->bus.read(s->bus.user, pa, size, out);
        if (!status && s->bus.memory_trace)
            s->bus.memory_trace(s->bus.user, s, pa, size, *out, 0);
        return status;
    }

    uint32_t value = 0;
    const unsigned first = bytes_to_page_end(ea);
    for (unsigned i = 0; i < size; i++, pa++) {
        if (i == first) {
            status = data_address(s, ea + i, 0, &pa);
            if (status) return status;
        }
        uint32_t byte;
        status = s->bus.read(s->bus.user, pa, 1, &byte);
        if (status) return status;
        if (s->bus.memory_trace)
            s->bus.memory_trace(s->bus.user, s, pa, 1, byte, 0);
        value = (value << 8) | byte;
    }
    *out = value;
    return 0;
}

static int wr(ppc_state *s, uint32_t ea, unsigned size, uint32_t val)
{
    const unsigned first = bytes_to_page_end(ea);
    uint32_t next_pa = 0;
    int status;
    if (size > first) {
        /* Validate the last byte before emitting any writes. In particular,
         * a fault on the second page leaves the first page untouched. */
        status = data_address(s, ea + size - 1, 1, &next_pa);
        if (status) return status;
        next_pa -= size - first - 1;
    }

    uint32_t pa;
    status = data_address(s, ea, 1, &pa);
    if (status) return status;
    if (size <= first) {
        if (s->bus.memory_trace)
            s->bus.memory_trace(s->bus.user, s, pa, size, val, 1);
        return s->bus.write(s->bus.user, pa, size, val);
    }

    for (unsigned i = 0; i < size; i++, pa++) {
        if (i == first) pa = next_pa;
        const uint32_t byte = (val >> (8 * (size - 1 - i))) & 0xffu;
        if (s->bus.memory_trace)
            s->bus.memory_trace(s->bus.user, s, pa, 1, byte, 1);
        status = s->bus.write(s->bus.user, pa, 1, byte);
        if (status) return status;
    }
    return 0;
}

#define TRY_ACCESS(expr) do { \
    const int access_status = (expr); \
    if (access_status != 0) return access_status < 0 ? access_status : -1; \
} while (0)

/* BO[4:1] in numeric bit order controls CR bypass, expected CR value,
 * CTR bypass and the choice of zero versus nonzero CTR. */
static int bc_taken(ppc_state *s, unsigned bo, unsigned bi)
{
    if (!(bo & 0x04)) {
        s->ctr--;
        if (!((s->ctr != 0) ^ ((bo >> 1) & 1)))
            return 0;
    }
    if (bo & 0x10)
        return 1;
    {
        const unsigned f   = (bi >> 2) & 7;
        const unsigned bit = 3 - (bi & 3);
        return ((ppc_cr_field_get(s->cr, f) >> bit) & 1) == ((bo >> 3) & 1);
    }
}

/* Update OV and latch SO on overflow. Carry and CR0 are updated separately. */
static void set_ov(ppc_state *s, int overflow)
{
    if (overflow) {
        s->xer |= PPC_XER_OV | PPC_XER_SO;
    } else {
        s->xer &= ~PPC_XER_OV;
    }
}

static void set_ca(ppc_state *s, int carry)
{
    if (carry) s->xer |= PPC_XER_CA;
    else       s->xer &= ~PPC_XER_CA;
}

/* Set CR0 from the signed result and copy the sticky XER[SO] bit. */
static void cr0_set_arith(ppc_state *s, int32_t r)
{
    unsigned f = 0;
    if (r < 0) f |= 8u;
    if (r > 0) f |= 4u;
    if (r == 0) f |= 2u;
    if (s->xer & PPC_XER_SO) f |= 1u;
    s->cr = ppc_cr_field_set(s->cr, 0, f);
}

static double fpr_double(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static uint64_t double_fpr(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

static uint32_t fp_result_class(uint64_t bits)
{
    const unsigned exponent = (unsigned)(bits >> 52) & 0x7ff;
    const uint64_t fraction = bits & UINT64_C(0x000fffffffffffff);
    const int negative = (bits >> 63) != 0;
    if (exponent == 0x7ff) return fraction ? 0x11 : negative ? 0x09 : 0x05;
    if (exponent == 0) return fraction ? (negative ? 0x18 : 0x14) : negative ? 0x12 : 0x02;
    return negative ? 0x08 : 0x04;
}

/* FEX and VX are derived from the exception flags and enables. FX is
 * sticky when an individual exception flag is newly set. */
static void fp_update_status(ppc_state *s, uint32_t value)
{
    const uint32_t invalid_flags = 0x01f80700u;
    const uint32_t exception_flags = 0x1ff80700u;
    if (value & ~s->fpscr & exception_flags) value |= 0x80000000u;
    value &= ~0x60000000u;
    if (value & invalid_flags) value |= 0x20000000u;
    if ((value >> 22) & value & 0xf8u) value |= 0x40000000u;
    s->fpscr = value;
}

/* Use a rounded single reciprocal and a double reciprocal square
 * root, with the result class and the corresponding sticky FPSCR flags. */
static void fp_reciprocal(ppc_state *s, unsigned dest, uint64_t source, int root)
{
    const uint64_t quiet_bit = UINT64_C(0x0008000000000000);
    const uint64_t abs_bits = source & UINT64_C(0x7fffffffffffffff);
    const uint64_t infinity = UINT64_C(0x7ff0000000000000);
    uint64_t result;
    uint32_t flags = 0;
    if (abs_bits > infinity) {
        if (!(source & quiet_bit)) flags = 0xa1000000u; /* FX, VX, VXSNAN */
        source |= quiet_bit;
        result = root ? source : double_fpr((double)(float)fpr_double(source));
    } else if (!abs_bits) {
        result = (source & (UINT64_C(1) << 63)) | infinity;
        flags = 0x84000000u; /* FX, ZX */
    } else if (root && (source >> 63)) {
        result = UINT64_C(0xfff8000000000000);
        flags = 0xa0000200u; /* FX, VX, VXSQRT */
    } else {
        const double value = fpr_double(source);
        result = double_fpr(root ? 1.0 / sqrt(value) : (double)(float)(1.0 / value));
    }
    s->fpr[dest] = result;
    fp_update_status(s, (s->fpscr & ~0x0001f000u) | flags | (fp_result_class(result) << 12));
}

static uint32_t fp_single_bits(double value)
{
    float single = (float)value;
    uint32_t bits;
    memcpy(&bits, &single, sizeof bits);
    return bits;
}

static int fp_memory(ppc_state *s, unsigned fr, uint32_t ea, unsigned form)
{
    const int is_double = (form & 2) != 0;
    const int is_store = (form & 4) != 0;
    if (is_double) {
        if (is_store) {
            const uint32_t hi = (uint32_t)(s->fpr[fr] >> 32);
            const uint32_t lo = (uint32_t)(s->fpr[fr] & 0xffffffffu);
            TRY_ACCESS(wr(s, ea, 4, hi));
            TRY_ACCESS(wr(s, ea + 4, 4, lo));
        } else {
            uint32_t hi = 0, lo = 0;
            TRY_ACCESS(rd(s, ea, 4, &hi));
            TRY_ACCESS(rd(s, ea + 4, 4, &lo));
            s->fpr[fr] = ((uint64_t)hi << 32) | lo;
        }
    } else {
        if (is_store) {
            TRY_ACCESS(wr(s, ea, 4, fp_single_bits(fpr_double(s->fpr[fr]))));
        } else {
            uint32_t bits;
            float single;
            TRY_ACCESS(rd(s, ea, 4, &bits));
            memcpy(&single, &bits, sizeof single);
            s->fpr[fr] = double_fpr(single);
        }
    }

    return 0;
}

static double fp_round_integer(double value, unsigned mode)
{
    switch (mode) {
    case 1: return trunc(value);
    case 2: return ceil(value);
    case 3: return floor(value);
    default: {
        const double low = floor(value);
        const double fraction = value - low;
        return low + (fraction > 0.5 || (fraction == 0.5 && fmod(low, 2.0) != 0.0));
    }
    }
}

int ppc_execute(ppc_state *s, uint32_t insn)
{
    const unsigned op  = insn >> 26;
    const unsigned rD  = (insn >> 21) & 0x1f;
    const unsigned rA  = (insn >> 16) & 0x1f;
    const unsigned rB  = (insn >> 11) & 0x1f;
    const unsigned rc  = insn & 1;
    const uint32_t uimm = insn & 0xffff;
    const int32_t  simm = (int16_t)(insn & 0xffff);
    uint32_t a, b, r;

    if (!s->bus.read && !s->bus.write) return -1;

    switch (op) {

    case 0x10: {   /* bc */
        /* BD is the 14-bit field in bits 2–15. The wider LI mask would include BO/BI. */
        const unsigned bo = rD, bi = rA;
        if (bc_taken(s, bo, bi)) {
            /* The relative base is the branch address. PC already points to the next instruction. */
            const uint32_t cur = s->pc - 4;
            uint32_t tgt;

            if (insn & 0x2) {
                tgt = (insn & 0xfffc);
            } else {
                int32_t d = (int32_t)(insn & 0xfffc);
                if (d & 0x8000) d -= 0x10000;
                tgt = cur + (uint32_t)d;
            }

            if (insn & 1) s->lr = s->pc;
            s->pc = tgt;
            return 1;
        }
        break;
    }
    case 0x12: {   /* b */
        /* LI occupies bits 2–25. The low two bits are zero for word alignment. */
        const uint32_t cur = s->pc - 4;
        uint32_t tgt;

        if (insn & 0x2) {
            tgt = (insn & 0x3fffffc);
        } else {
            int32_t d = (int32_t)(insn & 0x3fffffc);
            if (d & 0x2000000) d -= 0x4000000;
            tgt = cur + (uint32_t)d;
        }

        if (insn & 1) s->lr = s->pc;
        s->pc = tgt;
        return 1;
    }
    case 0x13: {   /* bclr, bcctr and CR operations */
        const uint32_t xo = (insn >> 1) & 0x3ff;
        if (xo == 0x010) {           /* bclr */
            if (bc_taken(s, rD, rA)) {
                uint32_t tgt = s->lr & ~3u;
                if (insn & 1) s->lr = s->pc;
                s->pc = tgt;
                return 1;
            }
            if (insn & 1) s->lr = s->pc;
            break;
        }
        if (xo == 0x032) {           /* rfi */
            /* Restore the TOC only if legacy exception entry saved it. A guest rfi
             * can also use SRR0/SRR1 written by software. */
            const uint32_t new_msr = s->mmu_603
                                   ? (s->msr & PPC_MSR_ILE) | (s->srr1 & 0xffffu) : s->srr1;
            gpr_bank_swap(s, new_msr);
            s->msr = new_msr;
            if (!s->mmu_603 && s->exc_toc_valid) s->gpr[2] = s->exc_toc;
            s->exc_toc_valid = 0;
            s->pc = s->srr0 & ~3u;
            return 1;
        }
        if (xo == 0x210) {           /* bcctr */
            if (bc_taken(s, rD, rA)) {
                uint32_t tgt = s->ctr & ~3u;
                if (insn & 1) s->lr = s->pc;
                s->pc = tgt;
                return 1;
            }
            if (insn & 1) s->lr = s->pc;
            break;
        }
        if (xo == 0) { /* mcrf */
            s->cr = ppc_cr_field_set(s->cr, rD >> 2,
                                    ppc_cr_field_get(s->cr, rA >> 2));
            break;
        }
        if (xo == 0x096) break; /* isync */
        const unsigned left = (s->cr >> (31 - rA)) & 1u;
        const unsigned right = (s->cr >> (31 - rB)) & 1u;
        unsigned value;
        switch (xo) {
        case 0x021: value = !(left | right); break;
        case 0x081: value = left & !right; break;
        case 0x0c1: value = left ^ right; break;
        case 0x0e1: value = !(left & right); break;
        case 0x101: value = left & right; break;
        case 0x121: value = left == right; break;
        case 0x1a1: value = left | !right; break;
        case 0x1c1: value = left | right; break;
        default: return -1;
        }
        const uint32_t mask = 0x80000000u >> rD;
        s->cr = (s->cr & ~mask) | (value ? mask : 0);
        break;
    }

    case 0x07:   /* mulli */
        s->gpr[rD] = (uint32_t)(s->gpr[rA] * (uint32_t)simm);
        break;
    case 0x08: { /* subfic */
        const uint32_t res = (uint32_t)simm - s->gpr[rA];
        set_ca(s, (uint32_t)simm >= s->gpr[rA]);
        s->gpr[rD] = res;
        break;
    }
    case 0x0c:   /* addic */
    case 0x0d: { /* addic. */
        const uint64_t sum = (uint64_t)s->gpr[rA] + (uint32_t)simm;
        s->gpr[rD] = (uint32_t)sum;
        set_ca(s, sum > 0xffffffffu);
        if (op == 0x0d) {
            cr0_set_arith(s, (int32_t)s->gpr[rD]);
            /* addic. records LT, GT, EQ and SO in CR0 without changing OV. */
        }
        break;
    }
    case 0x0e:   /* addi / li */
        s->gpr[rD] = (rA ? s->gpr[rA] : 0u) + (uint32_t)simm;
        break;
    case 0x0f:   /* addis / lis */
        s->gpr[rD] = (rA ? s->gpr[rA] : 0u) + (uimm << 16);
        break;

    case 0x0a:
        s->cr = ppc_cr_field_set(s->cr, rD >> 2,
                                 cr_from_cmpl(s->gpr[rA], uimm, s->xer));
        break;
    case 0x0b:
        s->cr = ppc_cr_field_set(s->cr, rD >> 2,
                                 cr_from_cmp((int32_t)s->gpr[rA], simm, s->xer));
        break;

    case 0x18: s->gpr[rA] = s->gpr[rD] | uimm;  break;   /* ori  */
    case 0x19: s->gpr[rA] = s->gpr[rD] | (uimm << 16); break; /* oris */
    case 0x1a: s->gpr[rA] = s->gpr[rD] ^ uimm;  break;   /* xori */
    case 0x1b: s->gpr[rA] = s->gpr[rD] ^ (uimm << 16); break; /* xoris */
    case 0x1c: { /* andi. */
        s->gpr[rA] = s->gpr[rD] & uimm;
        cr0_set_arith(s, (int32_t)s->gpr[rA]);
        break;
    }
    case 0x1d: { /* andis. */
        s->gpr[rA] = s->gpr[rD] & (uimm << 16);
        cr0_set_arith(s, (int32_t)s->gpr[rA]);
        break;
    }

    case 0x14: { /* rlwimi */
        const unsigned sh = rB, mb = (insn >> 6) & 0x1f, me = (insn >> 1) & 0x1f;
        const uint32_t m = mask_mb_me(mb, me);
        const uint32_t v = rotl32(s->gpr[rD], sh);
        s->gpr[rA] = (s->gpr[rA] & ~m) | (v & m);
        if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
        break;
    }
    case 0x15: { /* rlwinm */
        const unsigned sh = rB, mb = (insn >> 6) & 0x1f, me = (insn >> 1) & 0x1f;
        const uint32_t m = mask_mb_me(mb, me);
        s->gpr[rA] = rotl32(s->gpr[rD], sh) & m;
        if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
        break;
    }
    case 0x17: { /* rlwnm */
        const unsigned mb = (insn >> 6) & 0x1f, me = (insn >> 1) & 0x1f;
        const uint32_t m = mask_mb_me(mb, me);
        s->gpr[rA] = rotl32(s->gpr[rD], s->gpr[rB]) & m;
        if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
        break;
    }

    /* lmw/stmw transfer consecutive words from the named register through r31.
     * They must stay separate from the single-word load/store table. */
    case 0x2e: {                       /* lmw rD, d(rA) */
        uint32_t ea = (rA ? s->gpr[rA] : 0u) + (uint32_t)simm;
        for (unsigned r = rD; r < 32; r++) {
            uint32_t v = 0;
            TRY_ACCESS(rd(s, ea, 4, &v));
            s->gpr[r] = v;
            ea += 4;
        }
        break;
    }
    case 0x2f: {                       /* stmw rS, d(rA) */
        uint32_t ea = (rA ? s->gpr[rA] : 0u) + (uint32_t)simm;
        for (unsigned r = rD; r < 32; r++) {
            TRY_ACCESS(wr(s, ea, 4, s->gpr[r]));
            ea += 4;
        }
        break;
    }

    /* Integer loads and stores */
    case 0x20: case 0x21: case 0x22: case 0x23:
    case 0x24: case 0x25: case 0x26: case 0x27:
    case 0x28: case 0x29: case 0x2a: case 0x2b:
    case 0x2c: case 0x2d: {
        static const struct { unsigned size; int store; int update; } t[] = {
            {4,0,0},{4,0,1},{1,0,0},{1,0,1},
            {4,1,0},{4,1,1},{1,1,0},{1,1,1},
            {2,0,0},{2,0,1},{2,0,0},{2,0,1},
            {2,1,0},{2,1,1},
        };
        const unsigned i = op - 0x20;
        uint32_t ea = (rA ? s->gpr[rA] : 0u) + (uint32_t)simm;
        if (t[i].store) {
            TRY_ACCESS(wr(s, ea, t[i].size, s->gpr[rD]));
            if (t[i].update) s->gpr[rA] = ea;
        } else {
            uint32_t v = 0;
            TRY_ACCESS(rd(s, ea, t[i].size, &v));
            if (op == 0x2a || op == 0x2b) {
                if (v & 0x8000) v |= 0xffff0000u;
            }
            s->gpr[rD] = v;
            if (t[i].update) s->gpr[rA] = ea;
        }
        break;
    }

    /* ---- X-form / XO-form ---- */
    case 0x1f: {
        const uint32_t xo = (insn >> 1) & 0x3ff;
        a = s->gpr[rA];
        b = s->gpr[rB];

        if (xo == 0x000) {   /* cmpw */
            s->cr = ppc_cr_field_set(s->cr, rD >> 2, cr_from_cmp((int32_t)a, (int32_t)b, s->xer));
            break;
        }
        if (xo == 0x020) {   /* cmplw */
            s->cr = ppc_cr_field_set(s->cr, rD >> 2, cr_from_cmpl(a, b, s->xer));
            break;
        }
        if (xo == 0x004) {
            trap_word(s, rD, a, b);
            break;
        }

        /* mcrxr maps XER's SO, OV and CA flags into the CR field's SO,
         * EQ and GT positions, then clears all three XER flags. */
        if (xo == 0x200) {
            const unsigned crf = (insn >> 23) & 7u;
            uint32_t f = 0;
            if (s->xer & PPC_XER_SO) f |= 0x1u;      /* SO */
            if (s->xer & PPC_XER_OV) f |= 0x2u;
            if (s->xer & PPC_XER_CA) f |= 0x4u;
            s->cr = ppc_cr_field_set(s->cr, crf, f);
            s->xer &= ~(PPC_XER_SO | PPC_XER_OV | PPC_XER_CA);
            break;
        }

        if (xo == 0x053) { s->gpr[rD] = s->msr; break; }              /* mfmsr */
        if (xo == 0x092) {                                            /* mtmsr */
            /* mtmsr also switches the temporary register bank when MSR[TGPR] changes. */
            const uint32_t new_msr = s->gpr[rD];
            gpr_bank_swap(s, new_msr);
            s->msr = new_msr;
            break;
        }

        switch (xo) {
        case 0x132:  /* tlbie */
            memset(s->tlb[0][tlb_set(b)], 0, sizeof s->tlb[0][0]);
            memset(s->tlb[1][tlb_set(b)], 0, sizeof s->tlb[1][0]);
            if (s->mmu_603) tlb_page_clear(s, b);
            else tlb_page_set(s, b); /* legacy bitmap experiment */
            s->tlb_ops++;
            return 1;
        case 0x172:  /* tlbia */
            memset(s->tlb, 0, sizeof s->tlb);
            memset(s->tlb_next_way, 0, sizeof s->tlb_next_way);
            s->tlb_bitmap = 0;
            s->tlb_ops++;
            return 1;
        case 0x3d2:  /* tlbld */
        case 0x3f2:  /* tlbli */
            tlb_refill(s, b, xo == 0x3f2);
            if (!s->mmu_603 && xo == 0x3f2) s->tlb_bitmap = 0;
            if (!s->mmu_603 && xo == 0x3d2)
                tlb_page_set(s, s->tlb_imiss ? s->tlb_imiss : s->tlb_dmiss);
            s->tlb_ops++;
            return 1;
        case 0x112:  /* retained legacy opcode alias */
            if (s->mmu_603) return -1;
            tlb_page_set(s, b);
            s->tlb_ops++;
            return 1;
        case 0x044:  /* retained legacy opcode alias */
            if (s->mmu_603) return -1;
            tlb_page_clear(s, b);
            s->tlb_ops++;
            return 1;
        case 0x236:  /* tlbsync */
        case 0x286:  /* retained legacy opcode alias */
            return 1;
        }
        if (xo == 0x153) {                                           /* mfspr */
            const unsigned k = ppc_spr_of(insn);
            uint32_t v;
            switch (k) {
            case PPC_SPR_LR:    v = s->lr;    break;
            case PPC_SPR_CTR:   v = s->ctr;   break;
            case PPC_SPR_XER:   v = s->xer;   break;
            case PPC_SPR_SRR0:  v = s->srr0;  break;
            case PPC_SPR_SRR1:  v = s->srr1;  break;
            case PPC_SPR_DAR:   v = s->dar;   break;
            case PPC_SPR_DSISR: v = s->dsisr; break;
            case PPC_SPR_PVR:   v = PPC_PVR_603E; break;
            /* EAR is writable. BeOS uses its low nibble as the CPU ID and bit 31 as
             * an in-handler flag. Reads must observe guest writes to both. */
            case PPC_SPR_EAR:   v = s->spr[PPC_SPR_EAR]; break;
            case PPC_SPR_DEC:   v = s->dec; break;
            case 284:          v = (uint32_t)s->tb_ticks; break;
            case 285:          v = (uint32_t)(s->tb_ticks >> 32); break;
            /* The BeOS miss handlers use these SPRs to locate and match page entries. */
            case PPC_SPR_DMISS: v = s->tlb_dmiss; break;
            case PPC_SPR_DCMP:  v = s->tlb_dcmp;  break;
            case PPC_SPR_HASH1: v = s->tlb_hash1; break;
            case PPC_SPR_HASH2: v = s->tlb_hash2; break;
            case PPC_SPR_IMISS: v = s->tlb_imiss; break;
            case PPC_SPR_ICMP:  v = s->tlb_icmp;  break;
            default:            v = s->spr[k]; break;
            }
            s->gpr[rD] = v;
            break;
        }
        if (xo == 0x1d3) {                                           /* mtspr */
            /* The source is encoded in bits 21–25, the rD field. */
            const unsigned k = ppc_spr_of(insn);
            if (k == 16) break;   /* Writes to the hardwired TBL alias are ignored. */
            const uint32_t v = s->gpr[rD];
            switch (k) {
            case PPC_SPR_LR:    s->lr    = v;     break;
            case PPC_SPR_CTR:   s->ctr   = v;     break;
            case PPC_SPR_XER:   s->xer   = v & 0xe0000000u; break;
            case PPC_SPR_SRR0:  s->srr0  = v;     break;
            case PPC_SPR_SRR1:  s->srr1  = v;     break;
            case PPC_SPR_DAR:   s->dar   = v;     break;
            case PPC_SPR_DSISR: s->dsisr = v;     break;
            /* Writing DEC clears an undelivered decrementer interrupt. */
            case PPC_SPR_DEC:   s->dec = v; s->dec_pending = 0; break;
            case PPC_SPR_EAR:   s->spr[PPC_SPR_EAR] = v; break;
            case PPC_SPR_DMISS: s->tlb_dmiss = v; break;
            case PPC_SPR_DCMP:  s->tlb_dcmp  = v; break;
            case PPC_SPR_HASH1: s->tlb_hash1 = v; break;
            case PPC_SPR_HASH2: s->tlb_hash2 = v; break;
            case PPC_SPR_IMISS: s->tlb_imiss = v; break;
            case PPC_SPR_ICMP:  s->tlb_icmp  = v; break;
            default:            s->spr[k] = v;    break;
            }
            break;
        }
        if (xo == 0x173) {   /* mftb */
            /* TBU (269) and TBL (268) return halves of the same free-running counter. */
            /* Shift the combined selector field to decode the split operand. */
            const unsigned spr =
                (((insn >> 10) & 0x7c0) | (insn & 0xf800)) >> 6;
            if (spr == 269u) {          /* TBU */
                s->gpr[rD] = (uint32_t)(s->tb_ticks >> 32);
            } else {                    /* TBL */
                s->gpr[rD] = (uint32_t)(s->tb_ticks & 0xffffffffu);
            }
            break;
        }
        if (xo == 0x090) {   /* mtcrf */
            const unsigned crm = (insn >> 12) & 0xff;
            uint32_t m = 0;
            for (unsigned i = 0; i < 8; i++)
                if (crm & (1u << i)) m |= 0xfu << (i * 4);
            s->cr = (s->cr & ~m) | (s->gpr[rD] & m);
            break;
        }
        /* BeOS saves the entire CR with mfcr on exception entry and restores it with mtcrf. */
        if (xo == 0x013) { s->gpr[rD] = s->cr; break; }   /* mfcr */

        if (xo == 0x10a) {                                            /* add */
            const int64_t t = (int64_t)(int32_t)a + (int64_t)(int32_t)b;
            s->gpr[rD] = (uint32_t)(int32_t)t;
            set_ov(s, t != (int64_t)(int32_t)t);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x00a) {                                            /* addc */
            const uint64_t t = (uint64_t)a + b;
            s->gpr[rD] = (uint32_t)t;
            set_ca(s, t > 0xffffffffu);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x08a) {                                            /* adde */
            const uint64_t t = (uint64_t)a + b + ((s->xer & PPC_XER_CA) ? 1u : 0u);
            s->gpr[rD] = (uint32_t)t;
            set_ca(s, t > 0xffffffffu);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x0ea) {                                            /* addme */
            const uint64_t t = (uint64_t)a + 0xffffffffu +
                               ((s->xer & PPC_XER_CA) ? 1u : 0u);
            s->gpr[rD] = (uint32_t)t;
            set_ca(s, t > 0xffffffffu);
            set_ov(s, ((a & 0x80000000u) != 0) && ((int32_t)a != -1));
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x0ca) {                                            /* addze */
            const uint64_t t = (uint64_t)a + ((s->xer & PPC_XER_CA) ? 1u : 0u);
            s->gpr[rD] = (uint32_t)t;
            set_ca(s, t > 0xffffffffu);
            set_ov(s, (a == 0x7fffffffu) && ((s->xer & PPC_XER_CA) != 0));
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x0e8) {                                            /* subfme */
            const uint64_t t = (uint64_t)(~a) + 0xffffffffu +
                               ((s->xer & PPC_XER_CA) ? 1u : 0u);
            s->gpr[rD] = (uint32_t)t;
            set_ca(s, t > 0xffffffffu);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x0c8) {                                            /* subfze */
            const uint64_t t = (uint64_t)(~a) + ((s->xer & PPC_XER_CA) ? 1u : 0u);
            s->gpr[rD] = (uint32_t)t;
            set_ca(s, t > 0xffffffffu);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x028) {                                            /* subf */
            const int64_t t = (int64_t)(int32_t)b - (int64_t)(int32_t)a;
            s->gpr[rD] = (uint32_t)(int32_t)t;
            set_ov(s, t != (int64_t)(int32_t)t);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x068) {                                            /* neg */
            const int64_t t = -(int64_t)(int32_t)a;
            s->gpr[rD] = (uint32_t)(int32_t)t;
            set_ov(s, t != (int64_t)(int32_t)t);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x008) {                                            /* subfc */
            const uint64_t t = (uint64_t)b + (~a & 0xffffffffu) + 1u;
            s->gpr[rD] = (uint32_t)t;
            set_ca(s, t > 0xffffffffu);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x088) {                                            /* subfe */
            const uint64_t t = (uint64_t)b + (~a & 0xffffffffu) +
                               ((s->xer & PPC_XER_CA) ? 1u : 0u);
            s->gpr[rD] = (uint32_t)t;
            set_ca(s, t > 0xffffffffu);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x0eb) { s->gpr[rD] = a * b; if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]); break; }                     /* mullw */
        if (xo == 0x04b) { s->gpr[rD] = (uint32_t)(((int64_t)(int32_t)a * (int32_t)b) >> 32); if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]); break; }  /* mulhw */
        if (xo == 0x00b) { s->gpr[rD] = (uint32_t)(((uint64_t)a * b) >> 32); if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]); break; }                    /* mulhwu */
        if (xo == 0x1eb || xo == 0x3eb) {                             /* divw, divwo */
            const int overflow = a == 0x80000000u && b == UINT32_MAX;
            if (overflow) {
                /* The architecture leaves the quotient undefined. Keep the
                 * arm64 port's previous result without overflowing host C. */
                s->gpr[rD] = a;
            } else if (b != 0) {
                s->gpr[rD] = (uint32_t)((int32_t)a / (int32_t)b);
            }
            if (xo & 0x200) set_ov(s, overflow || b == 0);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }
        if (xo == 0x1cb || xo == 0x3cb) {                             /* divwu, divwuo */
            if (b != 0) s->gpr[rD] = a / b;
            if (xo & 0x200) set_ov(s, b == 0);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rD]);
            break;
        }

        if (xo == 0x01c) { s->gpr[rA] = s->gpr[rD] & b; if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]); break; }
        if (xo == 0x03c) { s->gpr[rA] = s->gpr[rD] & ~b; if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]); break; }
        if (xo == 0x07c) { s->gpr[rA] = ~(s->gpr[rD] | b); if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]); break; }
        if (xo == 0x11c) { s->gpr[rA] = ~(s->gpr[rD] ^ b); if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]); break; }
        if (xo == 0x13c) { s->gpr[rA] = s->gpr[rD] ^ b; if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]); break; }
        if (xo == 0x19c) { s->gpr[rA] = s->gpr[rD] | ~b; if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]); break; }
        if (xo == 0x1bc) { s->gpr[rA] = s->gpr[rD] | b; if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]); break; }
        if (xo == 0x1dc) { s->gpr[rA] = ~(s->gpr[rD] & b); if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]); break; }

        /* This interpreter uses the full rB value for slw and srw. Counts of 32
         * or more produce zero, so the guest's bit tests must not wrap modulo 32. */
        if (xo == 0x018) {   /* slw */
            const unsigned n = b;
            s->gpr[rA] = (n < 32) ? (n ? s->gpr[rD] << n : s->gpr[rD]) : 0u;
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
            break;
        }
        if (xo == 0x218) {   /* srw */
            const unsigned n = b;
            s->gpr[rA] = (n < 32) ? (n ? s->gpr[rD] >> n : s->gpr[rD]) : 0u;
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
            break;
        }
        if (xo == 0x318) {   /* sraw: counts of 32 or more produce the sign fill */
            const unsigned n = b;
            if (n >= 32) {
                s->gpr[rA] = (s->gpr[rD] & 0x80000000u) ? 0xffffffffu : 0u;
                if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
                break;
            }
            s->gpr[rA] = (uint32_t)((int32_t)s->gpr[rD] >> n);
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
            break;
        }
        if (xo == 0x338) {   /* srawi */
            /* The sh field overlaps the rB field but encodes an immediate count. */
            const unsigned n = (insn >> 11) & 0x1f;
            const int32_t src = (int32_t)s->gpr[rD];
            s->gpr[rA] = (uint32_t)(src >> n);
            set_ca(s, n != 0 && src < 0 && ((s->gpr[rD] << (32 - n)) != 0));
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
            break;
        }

        if (xo == 0x01a) {   /* cntlzw */
            uint32_t v = s->gpr[rD];
            unsigned n = 0;
            while (n < 32 && !(v & 0x80000000u)) { v <<= 1; n++; }
            s->gpr[rA] = n;
            if (rc) cr0_set_arith(s, (int32_t)n);
            break;
        }
        if (xo == 0x39a) {   /* extsh */
            s->gpr[rA] = (uint32_t)(int32_t)(int16_t)s->gpr[rD];
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
            break;
        }
        if (xo == 0x3ba) {   /* extsb */
            s->gpr[rA] = (uint32_t)(int32_t)(int8_t)s->gpr[rD];
            if (rc) cr0_set_arith(s, (int32_t)s->gpr[rA]);
            break;
        }

        /* Integer indexed loads/stores and their update forms. */
        switch (xo) {
        case 0x017: case 0x037: case 0x057: case 0x077:
        case 0x117: case 0x137: case 0x157: case 0x177:
        case 0x097: case 0x0b7: case 0x0d7: case 0x0f7:
        case 0x197: case 0x1b7: {
            const unsigned form = xo & ~0x20u;
            const unsigned size = form == 0x017 || form == 0x097 ? 4 :
                                  form == 0x057 || form == 0x0d7 ? 1 : 2;
            const int store = (form & 0x80) != 0;
            const int update = (xo & 0x20) != 0;
            const uint32_t ea = (rA ? a : 0u) + b;
            if (update && (!rA || (!store && rA == rD))) return -1;
            if (store) {
                TRY_ACCESS(wr(s, ea, size, s->gpr[rD]));
            } else {
                TRY_ACCESS(rd(s, ea, size, &r));
                if (form == 0x157 && (r & 0x8000u)) r |= 0xffff0000u;
                s->gpr[rD] = r;
            }
            if (update) s->gpr[rA] = ea;
            return 1;
        }
        default: break;
        }

        /* Indexed floating-point transfers share the D-form conversions. */
        if (xo >= 0x217 && xo <= 0x2f7 && (xo & 0x1f) == 0x17) {
            const unsigned form = (xo - 0x217) >> 5;
            const uint32_t ea = (rA ? a : 0u) + b;
            if ((form & 1u) && !rA) return -1;
            TRY_ACCESS(fp_memory(s, rD, ea, form));
            if (form & 1u) s->gpr[rA] = ea;
            return 1;
        }
        if (xo == 0x3d7) { /* stfiwx */
            TRY_ACCESS(wr(s, (rA ? a : 0u) + b, 4, (uint32_t)s->fpr[rD]));
            return 1;
        }

        /* Byte-reversed I/O keeps the original bus access width. */
        if (xo == 0x216 || xo == 0x316 || xo == 0x296 || xo == 0x396) {
            const uint32_t ea = (rA ? a : 0u) + b;
            const unsigned size = (xo & 0x100) ? 2 : 4;
            const int store = (xo & 0x80) != 0;
            uint32_t value = s->gpr[rD];
            if (!store) TRY_ACCESS(rd(s, ea, size, &value));
            uint32_t reversed = 0;
            for (unsigned i = 0; i < size; i++) {
                reversed = (reversed << 8) | (value & 0xffu);
                value >>= 8;
            }
            if (store) TRY_ACCESS(wr(s, ea, size, reversed));
            else s->gpr[rD] = reversed;
            break;
        }

        /* A zero rA field means a zero base. The guest changes r0 between lwarx
         * and stwcx., so reading GPR 0 as the base would move the reservation. */
        if (xo == 0x014) {   /* lwarx */
            const uint32_t ea = (rA ? a : 0u) + b;
            uint32_t pa;
            TRY_ACCESS(data_address(s, ea, 0, &pa));
            TRY_ACCESS(s->bus.read(s->bus.user, pa, 4, &r));
            s->gpr[rD] = r;
            s->reserve_ea = pa;
            break;
        }
        if (xo == 0x096) {   /* stwcx. */
            const uint32_t ea = (rA ? a : 0u) + b;
            uint32_t pa;
            TRY_ACCESS(data_address(s, ea, 1, &pa));
            const int ok = s->reserve_ea != UINT32_MAX && s->reserve_ea == pa;
            s->reserve_ea = UINT32_MAX;
            if (ok) TRY_ACCESS(s->bus.write(s->bus.user, pa, 4, s->gpr[rD]));
            const unsigned cr0 = (ok ? 2u : 0u) | ((s->xer & PPC_XER_SO) ? 1u : 0u);
            s->cr = ppc_cr_field_set(s->cr, 0, cr0);
            break;
        }

        if (xo == 0x3f6) {  /* dcbz */
            const uint32_t block_size = 32;
            const uint32_t ea = ((rA ? a : 0u) + b) & ~(block_size - 1);
            uint32_t pa;
            TRY_ACCESS(data_address(s, ea, 1, &pa));
            for (uint32_t offset = 0; offset < block_size; offset += 4)
                TRY_ACCESS(s->bus.write(s->bus.user, pa + offset, 4, 0));
            break;
        }

        /* Cache and synchronization operations with no interpreter effect. */
        if (xo == 0x256 || xo == 0x356 || xo == 0x3d6 ||
            xo == 0x036 || xo == 0x056 || xo == 0x0f6 || xo == 0x116 ||
            xo == 0x1d6)
            break;

        /* Segment register operations */
        if (xo == 0x0d2) { s->sr[rA & 0xf] = s->gpr[rD]; break; }        /* mtsr */
        if (xo == 0x0f2) { s->sr[b >> 28] = s->gpr[rD]; break; }         /* mtsrin */
        if (xo == 0x253) { s->gpr[rD] = s->sr[rA & 0xf]; break; }        /* mfsr */
        if (xo == 0x293) { s->gpr[rD] = s->sr[b >> 28]; break; }          /* mfsrin */

        /* String loads and stores */
        if (xo == 0x0a5) {   /* lswi */
            uint32_t ea = (rA ? a : 0);
            const unsigned n = !rB ? 32 : rB;
            uint32_t v = 0;
            for (unsigned i = 0; i < n; i++) {
                TRY_ACCESS(rd(s, ea + i, 1, &r));
                v = (v << 8) | (r & 0xff);
                if ((i & 3) == 3) { s->gpr[(rD + (i >> 2)) & 31] = v; v = 0; }
            }
            if (n & 3) s->gpr[(rD + (n >> 2)) & 31] = v << (8 * (4 - (n & 3)));
            break;
        }
        if (xo == 0x1a5) {   /* stswi */
            uint32_t ea = (rA ? a : 0);
            const unsigned n = !rB ? 32 : rB;
            for (unsigned i = 0; i < n; i++) {
                const uint32_t g = s->gpr[(rD + (i >> 2)) & 31];
                const uint32_t byte = (g >> (24 - 8 * (i & 3))) & 0xff;
                TRY_ACCESS(wr(s, ea + i, 1, byte));
            }
            break;
        }

        return -1;
    }

    case 0x30: case 0x31: case 0x32: case 0x33:
    case 0x34: case 0x35: case 0x36: case 0x37: {
        const uint32_t ea = (rA ? s->gpr[rA] : 0u) + (uint32_t)simm;
        if ((op & 1u) && !rA) return -1;
        TRY_ACCESS(fp_memory(s, rD, ea, op));
        if (op & 1u) s->gpr[rA] = ea;
        return 1;
    }

    case 0x3b:
    case 0x3f: {
        const uint32_t xo = (insn >> 1) & 0x3ff;
        if ((op == 0x3b && xo == 24) || (op == 0x3f && xo == 26)) {
            fp_reciprocal(s, rD, s->fpr[rB], op == 0x3f);
            if (rc) s->cr = ppc_cr_field_set(s->cr, 1, s->fpscr >> 28);
            break;
        }
        const double fa = fpr_double(s->fpr[rA]), fb = fpr_double(s->fpr[rB]);
        const double fc = fpr_double(s->fpr[(insn >> 6) & 31]);
        double result;
        int arithmetic = 1;
        switch (xo & 31u) {
        case 18: result = fa / fb; break;
        case 20: result = fa - fb; break;
        case 21: result = fa + fb; break;
        case 22: result = sqrt(fb); break;
        case 23: result = fa >= 0.0 ? fc : fb; break;
        case 25: result = fa * fc; break;
        case 28: result = fma(fa, fc, -fb); break;
        case 29: result = fma(fa, fc, fb); break;
        case 30: result = -fma(fa, fc, -fb); break;
        case 31: result = -fma(fa, fc, fb); break;
        default: arithmetic = 0; result = 0; break;
        }
        if (arithmetic) {
            s->fpr[rD] = double_fpr(op == 0x3b ? (double)(float)result : result);
        } else if (op != 0x3f) {
            return -1;
        } else if (xo == 0x000 || xo == 0x020) {
            const unsigned cc = isnan(fa) || isnan(fb) ? 1u : fa < fb ? 8u : fa > fb ? 4u : 2u;
            s->cr = ppc_cr_field_set(s->cr, rD >> 2, cc);
            s->fpscr = (s->fpscr & ~0xf000u) | (cc << 12);
        } else if (xo == 12) { /* frsp */
            s->fpr[rD] = double_fpr((double)(float)fb);
        } else if (xo == 14 || xo == 15) { /* fctiw / fctiwz */
            const double rounded = fp_round_integer(fb, xo == 15 ? 1 : s->fpscr & 3u);
            const uint32_t word = isnan(rounded) || rounded < -2147483648.0 ? 0x80000000u :
                                  rounded > 2147483647.0 ? 0x7fffffffu : (uint32_t)(int32_t)rounded;
            s->fpr[rD] = UINT64_C(0xfff8000000000000) | word;
        } else if (xo == 40 || xo == 72 || xo == 136 || xo == 264) {
            uint64_t bits = s->fpr[rB];
            const uint64_t sign = UINT64_C(1) << 63;
            if (xo == 40) bits ^= sign;
            if (xo == 136) bits |= sign;
            if (xo == 264) bits &= ~sign;
            s->fpr[rD] = bits;
        } else if (xo == 0x026 || xo == 0x046) { /* mtfsb1 / mtfsb0 */
            const uint32_t bit = 1u << (31 - rD);
            fp_update_status(s, xo == 0x046 ? s->fpscr & ~bit : s->fpscr | bit);
        } else if (xo == 0x040) { /* mcrfs */
            const unsigned shift = 28 - (rA >> 2) * 4;
            s->cr = ppc_cr_field_set(s->cr, rD >> 2, (s->fpscr >> shift) & 15);
            const uint32_t clearable = (0xfu << shift) & 0x9ff80700u;
            fp_update_status(s, s->fpscr & ~clearable);
        } else if (xo == 0x086) { /* mtfsfi */
            const unsigned shift = 28 - (rD >> 2) * 4;
            const uint32_t value = (insn >> 12) & 15;
            fp_update_status(s, (s->fpscr & ~(0xfu << shift)) | (value << shift));
        } else if (xo == 0x247) { /* mffs */
            s->fpr[rD] = UINT64_C(0xfff8000000000000) | s->fpscr;
        } else if (xo == 0x2c7) { /* mtfsf */
            const unsigned flm = (insn >> 17) & 0xff;
            const uint32_t v = (uint32_t)(s->fpr[rB] & 0xffffffffu);
            uint32_t value = s->fpscr;
            for (unsigned k = 0; k < 8; k++)
                if (flm & (1u << k))
                    value = (value & ~(0xfu << (k * 4))) | (v & (0xfu << (k * 4)));
            fp_update_status(s, value);
        } else {
            return -1;
        }
        if (rc) s->cr = ppc_cr_field_set(s->cr, 1, s->fpscr >> 28);
        break;
    }

    case 0x03:  /* twi */
        trap_word(s, rD, s->gpr[rA], (uint32_t)simm);
        break;

    case 0x11:   /* sc */
        ppc_raise(s, PPC_VEC_SYSTEM_CALL);
        return 1;

    default:
        return -1;
    }

    return 1;
}

static int tlb_page_mapped(const ppc_state *s, uint32_t ea)
{
    const uint32_t off = ea - s->tlb_ea_base;
    if (off >= 32u * 4096u) return 1;         /* Addresses outside the bitmap are treated as mapped. */
    return (int)((s->tlb_bitmap >> (31u - (off >> 12))) & 1u);
}

/* The legacy handler checks the first word at DCMP against the miss SPR.
 * Publish the slot address only after writing both words. */
int ppc_tlb_prepare_dcmp(ppc_state *s, uint32_t miss_ea, uint32_t pa)
{
    uint32_t slot;
    if (s->tlb_dcmp_buf == 0) return 0;

    slot = s->tlb_dcmp_buf + s->tlb_dcmp_cursor;
    s->tlb_dcmp_cursor += s->tlb_dcmp_stride ? s->tlb_dcmp_stride : 16u;
    if (s->tlb_dcmp_cursor >= 0x1000u) s->tlb_dcmp_cursor = 0;  /* Wrap within the scratch page. */

    if (s->bus.write(s->bus.user, slot,     4, miss_ea) != 0) return 0;
    if (s->bus.write(s->bus.user, slot + 4, 4, pa)      != 0) return 0;

    s->tlb_dcmp = slot;
    return 1;
}

static int fetch(ppc_state *s, uint32_t ea, uint32_t *insn, uint32_t *physical)
{
    uint32_t pa = ea, attr;
    if ((s->msr & PPC_MSR_IR) && bat_lookup(s, ea, 1, &pa, &attr)) {
        if ((attr & 3u) == 0 || (attr & 8u)) {
            storage_exception(s, ea, 0x400,
                              (attr & 8u) ? 0x10000000u : 0x08000000u);
            return PPC_RD_FAULT;
        }
        goto read_instruction;
    }
    if (s->mmu_603 && (s->msr & PPC_MSR_IR)) {
        if (page_address(s, ea, 1, 0, &pa) != 0) return PPC_RD_FAULT;
        goto read_instruction;
    }
    if (s->mmu_fault_on && (s->msr & PPC_MSR_IR) && mmu_unmapped_window(s, ea)) {
        s->tlb_imiss = ea;
        s->tlb_dmiss = ea;
        ppc_tlb_prepare_dcmp(s, ea, (ea & 0xfffff000u) | 0x10u);
        s->mmu_isi++;
        mmu_page_claim(s, ea);
        ppc_raise(s, PPC_VEC_ISI);
        return PPC_RD_FAULT;
    }
    if (s->tlb_model_on && (s->msr & PPC_MSR_IR) && !tlb_page_mapped(s, ea)) {
        s->tlb_imiss = ea;
        s->tlb_dmiss = ea;
        /* The bitmap model uses identity mapping for the legacy miss record. */
        ppc_tlb_prepare_dcmp(s, ea, ea);
        ppc_raise(s, PPC_VEC_ISI);
        return PPC_RD_FAULT;
    }

read_instruction:
    if (s->bus.translate) pa = s->bus.translate(s->bus.user, pa, 1);
    *physical = pa;
    if (s->bus.read(s->bus.user, pa, 4, insn) != 0) *insn = 0;
    return 0;
}

int ppc_step(ppc_state *s)
{
    const uint32_t cur = s->pc;
    uint32_t insn, physical;
    s->idle_branch = 0;
    if (fetch(s, cur, &insn, &physical) == PPC_RD_FAULT) {
        s->insn_count++;
        return 1;
    }
    if (s->bus.instruction_trace) s->bus.instruction_trace(s->bus.user, s, insn);

    if (insn == 0x48000000u) { /* Relative unconditional branch to self, no link. */
        s->idle_branch = 1;
        s->idle_branch_pa = physical;
    } else {
        s->pc = cur + 4;

        const int r = ppc_execute(s, insn);
        if (r == PPC_RD_FAULT) {
            /* The access already redirected execution to the storage exception vector. */
            s->insn_count++;
            return 1;
        }
        if (r < 0) {
            const int firmware = s->bus.firmware_call ?
                s->bus.firmware_call(s->bus.user, physical, insn) : 0;
            if (firmware) {
                if (firmware < 0) s->pc = cur;
                s->insn_count++;
                return 1;
            }
            /* The firmware hook did not handle the instruction. Report a program exception and stop. */
            if (s->exception) s->exception(s, 0x700);
            return -1;
        }
    }

    if (s->pc == cur) {
        s->idle_insns++;
        if (s->spin_pc == cur) {
            if (s->spin_count != 0xffffffffu) s->spin_count++;
        } else {
            s->spin_pc = cur;
            s->spin_count = 1;
        }
    } else {
        s->spin_pc = 0;
        s->spin_count = 0;
    }

    s->insn_count++;
    return 1;
}

uint64_t ppc_run(ppc_state *s, uint64_t max_insns)
{
    uint64_t n = 0;
    while (n < max_insns && s->exit_code == 0) {
        if (ppc_step(s) < 0) break;
        n++;
    }
    return n;
}

void ppc_reset(ppc_state *s)
{
    memset(s, 0, sizeof(*s));
    /* Start with external interrupts enabled. */
    s->msr = 0x0000a000u;
    /* Starting at all ones avoids an underflow on the first decrement. */
    s->dec = 0xffffffffu;
    s->dec_pending = 0;
    s->reserve_ea = 0xffffffffu;
    s->pc = 0xfff00100u;   /* BeBox reset vector. */
}

int ppc_raise(ppc_state *s, unsigned vector)
{
    if (s->mmu_603) {
        storage_exception(s, s->pc, vector & ~3u, 0);
        return 1;
    }
    s->idle_branch = 0;
    s->srr0 = s->pc;
    s->srr1 = s->msr;
    s->exc_toc   = s->gpr[2];
    s->exc_stack = s->gpr[1];
    s->exc_toc_valid = 1;
    s->msr &= ~(PPC_MSR_EE | PPC_MSR_RI);
    s->pc = vector & ~3u;
    return 1;
}

/* The first underflow latches an interrupt. A DEC write or interrupt
 * delivery clears the latch. */
int ppc_dec_tick(ppc_state *s, uint32_t n)
{
    if (n == 0) return 0;

    const uint64_t before = s->dec;
    if (before >= n) {
        s->dec = (uint32_t)(before - n);
        return 0;
    }
    s->dec = (uint32_t)(0x100000000ull + before - n);
    s->dec_pending = 1;
    return 1;
}

/* Deliver a pending decrementer interrupt at an instruction boundary when
 * MSR[EE] enables it. Clear the latch after delivery. */
int ppc_dec_irq_pending(const ppc_state *s)
{
    return s->dec_pending && (s->msr & PPC_MSR_EE);
}
