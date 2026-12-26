/* PowerPC 603/603e interpreter for the BeBox. The core handles CPU address
 * translation and accesses memory and devices through big-endian bus callbacks. */

#ifndef BEBOX_PPC_H
#define BEBOX_PPC_H

#include <stdint.h>
#include <stddef.h>

/* PowerPC numbers bits from the MSB. CR0 occupies bits 31 through 28
 * in numeric order. Within a CR field, the masks are LT, GT, EQ and SO. */
#define PPC_CR_LT 0x80000000u
#define PPC_CR_GT 0x40000000u
#define PPC_CR_EQ 0x20000000u
#define PPC_CR_SO 0x10000000u

/* ---- XER ---- */
#define PPC_XER_SO 0x80000000u
#define PPC_XER_OV 0x40000000u
#define PPC_XER_CA 0x20000000u

#define PPC_MSR_TGPR 0x00020000u
#define PPC_MSR_ILE  0x00010000u
#define PPC_MSR_IP   0x00000040u
#define PPC_MSR_EE   0x00008000u   /* External interrupt enable. */
#define PPC_MSR_PR   0x00004000u   /* Problem state. */
#define PPC_MSR_FP   0x00002000u   /* Floating-point available. */
#define PPC_MSR_ME   0x00001000u   /* Machine check enable. */
#define PPC_MSR_SE   0x00000400u   /* Single-step trace */
#define PPC_MSR_BE   0x00000200u   /* Branch trace */
#define PPC_MSR_IR   0x00000020u   /* Instruction relocation. */
#define PPC_MSR_DR   0x00000010u   /* Data relocation. */
#define PPC_MSR_RI   0x00000002u   /* Recoverable interrupt. */
#define PPC_MSR_LE   0x00000001u   /* Little-endian mode. */

/* BeOS identifies the CPU family from the high half of PVR. */
#define PPC_SPR_PVR          287u
#define PPC_SPR_EAR          282u

/* PowerPC 603 software-managed TLB registers. */
#define PPC_SPR_DMISS 976u
#define PPC_SPR_DCMP  977u
#define PPC_SPR_HASH1 978u
#define PPC_SPR_HASH2 979u
#define PPC_SPR_IMISS 980u
#define PPC_SPR_ICMP  981u
#define PPC_SPR_RPA   982u
#define PPC_TLB_SETS 32u

/* Maximum number of claimed pages in the legacy fault model. */
#define PPC_MMU_PAGES       256u
#define PPC_PVR_603          0x00030001u
#define PPC_PVR_603E         0x00060100u  /* PID6-603e */

#define PPC_SPR_XER   1
#define PPC_SPR_LR    8
#define PPC_SPR_CTR   9
#define PPC_SPR_DSISR 18
#define PPC_SPR_DAR   19
#define PPC_SPR_DEC   22
#define PPC_SPR_SDR1  25
#define PPC_SPR_SRR0  26
#define PPC_SPR_SRR1  27
#define PPC_SPR_IBAT0U 528u
#define PPC_SPR_DBAT0U 536u

/* Exception vectors. */
#define PPC_VEC_SYSTEM_RESET 0x00000100u
#define PPC_VEC_EXTERNAL     0x00000500u
#define PPC_VEC_ALIGNMENT    0x00000600u
#define PPC_VEC_PROGRAM      0x00000700u
#define PPC_VEC_DECREMENTER  0x00000900u
#define PPC_VEC_SYSTEM_CALL  0x00000c00u
/* The BeBox uses the SMI vector for interprocessor signaling. */
#define PPC_VEC_SMI          0x00001400u
#define PPC_VEC_DSI          0x00001000u   /* Legacy data storage fault. */
#define PPC_VEC_ISI          0x00001100u   /* Legacy instruction storage fault. */

enum { PPC_BUS_RETRY = -3 };

/* Memory callbacks return zero on success, PPC_BUS_RETRY for a pending
 * data read, or another nonzero result on bus error.
 * Accesses are 1, 2 or 4 bytes, with values assembled in big-endian order. */
struct ppc_state;
typedef struct ppc_bus {
    void *user;
    int (*read)(void *user, uint32_t ea, unsigned size, uint32_t *out);
    int (*write)(void *user, uint32_t ea, unsigned size, uint32_t val);
    /* Optional final translation hook for instruction reads. */
    uint32_t (*translate)(void *user, uint32_t ea, int is_fetch);
    /* Negative parks at the instruction, positive consumes it, zero is illegal. */
    int (*firmware_call)(void *user, uint32_t physical, uint32_t instruction);
    void (*instruction_trace)(void *user, const struct ppc_state *cpu, uint32_t instruction);
    void (*memory_trace)(void *user, const struct ppc_state *cpu,
                         uint32_t address, unsigned size, uint32_t value, int writing);
} ppc_bus;

typedef struct ppc_state {
    uint32_t gpr[32];
    uint32_t pc;

    uint32_t cr;
    uint32_t lr;
    uint32_t ctr;
    uint32_t xer;
    uint32_t msr;
    uint32_t srr0;
    uint32_t srr1;

    /* Legacy exception snapshot. The BeOS storage handler repurposes r2 as
     * a pointer to DCMP. This path restores the interrupted TOC on rfi. */
    uint32_t gpr_bank[4];   /* temporary r0–r3 when MSR[TGPR] toggles */

    uint32_t exc_toc;    /* Saved r2. */
    uint32_t exc_stack;  /* Legacy snapshot field retained in native save states. */
    /* Set only on exception entry through the legacy path. An rfi from a
     * software-built frame has no saved TOC. */
    int      exc_toc_valid;

    /* The legacy fault model tracks claimed pages in the kernel's deliberately
     * unmapped window. After the first fault, the same page can be retried. */
    uint32_t mmu_page[PPC_MMU_PAGES];
    int      mmu_count;
    int      mmu_fault_on;
    uint64_t mmu_dsi;         /* Legacy data fault count. */
    uint64_t mmu_isi;         /* Legacy instruction fault count. */
    uint32_t dar;
    uint32_t dsisr;

    uint32_t sr[16];  /* Segment registers. */

    /* Store the 64-bit register bit patterns so raw transfers preserve all bits. */
    uint64_t fpr[32];
    uint32_t fpscr;

    /* Read-only processor version, selected from the machine model. */
    uint32_t pvr;

    /* Backing storage for SPRs that have no dedicated field. */
    uint32_t spr[1024];

    /* The guest reads EAR's low nibble to select per-CPU data. The machine
     * seeds EAR from this ID at initialization. */
    uint32_t cpu_id;

    uint32_t tlb_dmiss, tlb_dcmp, tlb_hash1, tlb_hash2, tlb_imiss, tlb_icmp;
    struct {
        uint32_t compare, effective_page, rpa;
    } tlb[2][PPC_TLB_SETS][2];  /* data/instruction, set, way */
    uint8_t tlb_next_way[2][PPC_TLB_SETS];
    int mmu_603;              /* use the 603 TLB and its miss exceptions */
    int tlb_model_on;         /* legacy bitmap experiment */

    /* Legacy TLB bitmap. From tlb_ea_base, each of 32 bits maps a 4 KiB page,
     * most significant bit first. */
    uint32_t tlb_bitmap;   /* ctx+0x1a4 */
    uint32_t tlb_ea_base;

    /* Scratch ring for legacy DCMP miss records. */
    uint32_t tlb_dcmp_buf;      /* Scratch page base. Zero disables the buffer. */
    uint32_t tlb_dcmp_stride;   /* Bytes per slot. Zero uses 16. */
    uint32_t tlb_dcmp_cursor;   /* Next slot offset from tlb_dcmp_buf. */

    /* Consecutive instructions returning to the same PC. */
    uint32_t illegal_instruction; /* Diagnostic only, set on an unhandled opcode. */
    uint32_t spin_pc;
    uint32_t spin_count;
    uint32_t idle_branch_pa; /* Physical address of the last executed `b .` */
    int idle_branch;

    /* The verbose CPU total subtracts these instructions from insn_count.
     * Unlike spin_count, this total survives leaving a spin loop. */
    uint64_t idle_insns;

    /* Physical reservation address for lwarx/stwcx. UINT32_MAX means no reservation. */
    uint32_t reserve_ea;

    /* Count executed TLB maintenance operations for diagnostics. */
    uint64_t tlb_ops;

    uint64_t insn_count;

    uint64_t tb_ticks;
    uint32_t tb_clock_remainder;

    /* Decrementer counts timebase ticks, not processor cycles. */
    uint32_t dec;
    /* A decrementer underflow is pending. Writing DEC cancels it. */
    int dec_pending;

    ppc_bus bus;

    /* Notification for an unhandled instruction. ppc_step ignores the callback's
     * return value. */
    int (*exception)(struct ppc_state *s, unsigned vector);

    uint32_t exit_code;   /* A nonzero value stops ppc_run. */
} ppc_state;

void ppc_reset(ppc_state *s);

/* Enter an exception vector after saving PC and MSR. Return 1 after entry. */
int ppc_raise(ppc_state *s, unsigned vector);

/* Write a {miss address, physical address} record for a legacy handler and
 * point DCMP at it. Return 0 if the buffer is disabled or a write fails. */
int ppc_tlb_prepare_dcmp(ppc_state *s, uint32_t miss_ea, uint32_t pa);

/* Advance DEC by n timebase ticks. Return 1 on underflow. */
int ppc_dec_tick(ppc_state *s, uint32_t n);

/* True when a latched decrementer interrupt can be delivered (MSR[EE] is set). */
int ppc_dec_irq_pending(const ppc_state *s);

/* Return 1 for execution, exception entry or a bus wait cycle, and -1 for
 * an unhandled instruction. A pending load keeps the PC at the instruction. */
int ppc_step(ppc_state *s);

/* Resolve an already accessible address without invoking the bus, changing
 * TLB state or raising an exception. Returns 1 on success. */
int ppc_address_resident(const ppc_state *s, uint32_t ea, int instruction,
                         int store, uint32_t *physical);

/* Execute up to max_insns steps. Stop early on a nonzero exit_code or an
 * unhandled instruction. Return the number of completed steps. */
uint64_t ppc_run(ppc_state *s, uint64_t max_insns);

/* Extract CR field n (0 through 7) into the low four bits. */
unsigned ppc_cr_field_get(uint32_t cr, unsigned n);
/* Replace CR field n with the low four bits of val. */
uint32_t ppc_cr_field_set(uint32_t cr, unsigned n, unsigned val);

/* Decode the split SPR number in an instruction. */
unsigned ppc_spr_of(uint32_t insn);

/* Execute the decoded instruction word with PC already advanced by four.
 * Return 1 on success or a negative access or decode status. */
int ppc_execute(ppc_state *s, uint32_t insn);

#endif /* BEBOX_PPC_H */
