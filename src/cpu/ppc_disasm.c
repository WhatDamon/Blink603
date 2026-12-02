/* PowerPC instruction formatting for guest traces. */

#include "cpu/ppc_disasm.h"

#include <stdio.h>
#include <string.h>

/* Extended opcode table for X-form instructions under opcode 0x1f. */
typedef struct { uint16_t xo; const char *name; uint8_t form; } xop_entry;

static const xop_entry k_xop[] = {
    { 0x10a, "add", 0 },
    { 0x00a, "addc", 0 },
    { 0x08a, "adde", 0 },
    { 0x0ea, "addme", 3 },
    { 0x0ca, "addze", 3 },
    { 0x028, "subf", 0 },
    { 0x008, "subfc", 0 },
    { 0x088, "subfe", 0 },
    { 0x0e8, "subfme", 3 },
    { 0x0c8, "subfze", 3 },
    { 0x068, "neg", 3 },
    { 0x0eb, "mullw", 0 },
    { 0x04b, "mulhw", 0 },
    { 0x00b, "mulhwu", 0 },
    { 0x1eb, "divw", 0 },
    { 0x1cb, "divwu", 0 },
    { 0x3eb, "divwo", 0 },
    { 0x3cb, "divwuo", 0 },
    { 0x01c, "and", 1 },
    { 0x03c, "andc", 1 },
    { 0x07c, "nor", 1 },
    { 0x11c, "eqv", 1 },
    { 0x13c, "xor", 1 },
    { 0x19c, "orc", 1 },
    { 0x1bc, "or", 1 },
    { 0x1dc, "nand", 1 },
    { 0x018, "slw", 1 },
    { 0x218, "srw", 1 },
    { 0x318, "sraw", 1 },
    { 0x01a, "cntlzw", 2 },
    { 0x39a, "extsh", 2 },
    { 0x3ba, "extsb", 2 },
    { 0x017, "lwzx", 0 },
    { 0x037, "lwzux", 0 },
    { 0x057, "lbzx", 0 },
    { 0x077, "lbzux", 0 },
    { 0x117, "lhzx", 0 },
    { 0x137, "lhzux", 0 },
    { 0x157, "lhax", 0 },
    { 0x177, "lhaux", 0 },
    { 0x216, "lwbrx", 0 },
    { 0x316, "lhbrx", 0 },
    { 0x014, "lwarx", 0 },
    { 0x215, "lswx", 0 },
    { 0x097, "stwx", 0 },
    { 0x0b7, "stwux", 0 },
    { 0x0d7, "stbx", 0 },
    { 0x0f7, "stbux", 0 },
    { 0x197, "sthx", 0 },
    { 0x1b7, "sthux", 0 },
    { 0x296, "stwbrx", 0 },
    { 0x396, "sthbrx", 0 },
    { 0x096, "stwcx.", 0 },
    { 0x295, "stswx", 0 },
    { 0x217, "lfsx", 0 },
    { 0x237, "lfsux", 0 },
    { 0x257, "lfdx", 0 },
    { 0x277, "lfdux", 0 },
    { 0x297, "stfsx", 0 },
    { 0x2b7, "stfsux", 0 },
    { 0x2d7, "stfdx", 0 },
    { 0x2f7, "stfdux", 0 },
    { 0x3d7, "stfiwx", 0 },
    { 0x036, "dcbst", 5 },
    { 0x056, "dcbf", 5 },
    { 0x0f6, "dcbtst", 5 },
    { 0x116, "dcbt", 5 },
    { 0x1d6, "dcbi", 5 },
    { 0x3d6, "icbi", 5 },
    { 0x3f6, "dcbz", 5 },
    { 0x256, "sync", 4 },
    { 0x356, "eieio", 4 },
    { 0x236, "tlbsync", 4 },
    { 0x172, "tlbia", 4 },
};

static const char *const k_cond_lt[]  = { "lt", "gt", "eq", "so" };
static const char *const k_cond_ge[]  = { "ge", "le", "ne", "ns" };

/* Use the original branch condition spellings. The caller supplies at least 16 bytes. */
static void cond_text(uint32_t bo, uint32_t bi, char *out)
{
    if ((bo & 0x14) == 0x14) {
        out[0] = '\0';
        return;
    }
    if ((bo & 0x1c) == 0x0c) {
        snprintf(out, 16, "%s cr%u", k_cond_lt[bi & 3], bi >> 2);
        return;
    }
    if ((bo & 0x1c) == 0x04) {
        snprintf(out, 16, "%s cr%u", k_cond_ge[bi & 3], bi >> 2);
        return;
    }
    if ((bo & 0x16) == 0x10) {
        snprintf(out, 16, "dnz");
        return;
    }
    if ((bo & 0x16) == 0x12) {
        snprintf(out, 16, "dz");
        return;
    }
    snprintf(out, 16, "bo=%u bi=%u", bo, bi);
}

/* The high half of the SPR number is in bits 11–15, the low half in bits 16–20. */
static unsigned spr_field(uint32_t insn)
{
    return (((insn >> 11) & 0x1f) << 5) | ((insn >> 16) & 0x1f);
}

#define PPC_DEC ((uint32_t)22)

static const char *spr_name(unsigned spr)
{
    switch (spr) {
    case 1:  return "xer";
    case 8:  return "lr";
    case 9:  return "ctr";
    case 18: return "dsisr";
    case 19: return "dar";
    case 22: return "dec";
    case 25: return "sdr1";
    case 26: return "srr0";
    case 27: return "srr1";
    case 282: return "ear";
    case 287: return "pvr";
    default: return "spr?";
    }
}

int ppc_disasm(uint32_t pc, uint32_t insn, char *out, size_t out_len)
{
    if (!out || out_len < 8) return -1;

    char buf[PPC_DISASM_MAX];

    const uint32_t op   = insn >> 26;
    const uint32_t rD   = (insn >> 21) & 0x1f;
    const uint32_t rA   = (insn >> 16) & 0x1f;
    const uint32_t rB   = (insn >> 11) & 0x1f;
    const int16_t  simm = (int16_t)(insn & 0xffff);
    const uint32_t uimm = insn & 0xffff;

    const char *lk = (insn & 1) ? "l" : "";
    const char *aa = (insn & 2) ? "a" : "";
    const char *rec = (insn & 1) ? "." : "";

    int known = 1;

    switch (op) {

    case 0x03:
        snprintf(buf, sizeof(buf), "twi %u,r%u,%d", rD, rA, (int)simm);
        break;

    case 0x07:
        snprintf(buf, sizeof(buf), "mulli r%u,r%u,%d", rD, rA, (int)simm);
        break;

    case 0x08:
        snprintf(buf, sizeof(buf), "subfic r%u,r%u,%d", rD, rA, (int)simm);
        break;

    case 0x0a:
        snprintf(buf, sizeof(buf), "cmplwi cr%u,r%u,0x%x", rD >> 2, rA, uimm);
        break;

    case 0x0b:
        snprintf(buf, sizeof(buf), "cmpwi cr%u,r%u,%d", rD >> 2, rA, (int)simm);
        break;

    case 0x0c:
        snprintf(buf, sizeof(buf), "addic r%u,r%u,%d", rD, rA, (int)simm);
        break;

    case 0x0d:
        snprintf(buf, sizeof(buf), "addic. r%u,r%u,%d", rD, rA, (int)simm);
        break;

    case 0x0e:
        if (rA == 0)
            snprintf(buf, sizeof(buf), "li r%u,%d", rD, (int)simm);
        else
            snprintf(buf, sizeof(buf), "addi r%u,r%u,%d", rD, rA, (int)simm);
        break;

    case 0x0f:
        if (rA == 0)
            snprintf(buf, sizeof(buf), "lis r%u,0x%x", rD, uimm);
        else
            snprintf(buf, sizeof(buf), "addis r%u,r%u,0x%x", rD, rA, uimm);
        break;

    case 0x10: {
        uint32_t target = (uint32_t)((int32_t)(simm & (int16_t)0xfffc));
        uint32_t bo = (insn >> 21) & 0x1f;
        uint32_t bi = (insn >> 16) & 0x1f;
        char cond[16];
        if (!(insn & 2)) target += pc;
        cond_text(bo, bi, cond);
        snprintf(buf, sizeof(buf), "bc%s%s %s,0x%08x", lk, aa, cond, target);
        break;
    }

    case 0x11:
        snprintf(buf, sizeof(buf), "sc");
        break;

    case 0x12: {
        uint32_t target = insn & 0x3fffffc;
        if (insn & 0x2000000) target |= 0xfc000000;
        if (!(insn & 2)) target += pc;
        snprintf(buf, sizeof(buf), "b%s%s 0x%08x", lk, aa, target);
        break;
    }

    case 0x13: {
        const uint32_t xo = (insn >> 1) & 0x3ff;
        const uint32_t bo = (insn >> 21) & 0x1f;
        const uint32_t bi = (insn >> 16) & 0x1f;
        char cond[16];
        switch (xo) {
        case 0x000:
            snprintf(buf, sizeof(buf), "mcrf cr%u,cr%u", rD >> 2, rA >> 2);
            break;
        case 0x010:
            cond_text(bo, bi, cond);
            snprintf(buf, sizeof(buf), "bclr%s %s", lk, cond);
            break;
        case 0x021:
            snprintf(buf, sizeof(buf), "crnor %u,%u,%u", rD, rA, rB);
            break;
        case 0x032:
            snprintf(buf, sizeof(buf), "rfi");
            break;
        case 0x081:
            snprintf(buf, sizeof(buf), "crandc %u,%u,%u", rD, rA, rB);
            break;
        case 0x096:
            snprintf(buf, sizeof(buf), "isync");
            break;
        case 0x0c1:
            snprintf(buf, sizeof(buf), "crxor %u,%u,%u", rD, rA, rB);
            break;
        case 0x0e1:
            snprintf(buf, sizeof(buf), "crnand %u,%u,%u", rD, rA, rB);
            break;
        case 0x101:
            snprintf(buf, sizeof(buf), "crand %u,%u,%u", rD, rA, rB);
            break;
        case 0x121:
            snprintf(buf, sizeof(buf), "creqv %u,%u,%u", rD, rA, rB);
            break;
        case 0x1a1:
            snprintf(buf, sizeof(buf), "crorc %u,%u,%u", rD, rA, rB);
            break;
        case 0x1c1:
            snprintf(buf, sizeof(buf), "cror %u,%u,%u", rD, rA, rB);
            break;
        case 0x210:
            cond_text(bo, bi, cond);
            snprintf(buf, sizeof(buf), "bcctr%s %s", lk, cond);
            break;
        default:
            known = 0;
            break;
        }
        break;
    }

    /* Keep the original trace's register order for these rotate instructions. */
    case 0x14:
        snprintf(buf, sizeof(buf), "rlwimi%s r%u,r%u,%u,%u,%u", rec,
                 rA, rD, (insn >> 11) & 0x1f, (insn >> 6) & 0x1f, (insn >> 1) & 0x1f);
        break;

    case 0x15:
        snprintf(buf, sizeof(buf), "rlwinm%s r%u,r%u,%u,%u,%u", rec,
                 rA, rD, (insn >> 11) & 0x1f, (insn >> 6) & 0x1f, (insn >> 1) & 0x1f);
        break;

    case 0x17:
        snprintf(buf, sizeof(buf), "rlwnm%s r%u,r%u,r%u,%u,%u", rec,
                 rA, rD, rB, (insn >> 6) & 0x1f, (insn >> 1) & 0x1f);
        break;

    case 0x18:
        /* The original trace spells ori r0,r0,0 as nop. */
        if (insn == 0x60000000u) snprintf(buf, sizeof(buf), "nop");
        else snprintf(buf, sizeof(buf), "ori r%u,r%u,0x%x", rA, rD, uimm);
        break;
    case 0x19:
        snprintf(buf, sizeof(buf), "oris r%u,r%u,0x%x", rA, rD, uimm);
        break;
    case 0x1a:
        snprintf(buf, sizeof(buf), "xori r%u,r%u,0x%x", rA, rD, uimm);
        break;
    case 0x1b:
        snprintf(buf, sizeof(buf), "xoris r%u,r%u,0x%x", rA, rD, uimm);
        break;
    case 0x1c:
        snprintf(buf, sizeof(buf), "andi. r%u,r%u,0x%x", rA, rD, uimm);
        break;
    case 0x1d:
        snprintf(buf, sizeof(buf), "andis. r%u,r%u,0x%x", rA, rD, uimm);
        break;

    case 0x1f: {
        /* mtmsr takes its source from the rD field. */
        if (((insn >> 1) & 0x3ff) == 0x092) {
            snprintf(buf, sizeof(buf), "mtmsr r%u", rD);
            break;
        }
        const uint32_t xo = (insn >> 1) & 0x3ff;

        if (xo == 0x173) {
            snprintf(buf, sizeof(buf), "mftb r%u,%u", rD,
                     (((insn >> 10) & 0x7c0) | (insn & 0xf800)) >> 6);
            break;
        }
        if (xo == 0x0d2) {
            snprintf(buf, sizeof(buf), "mtsr sr%u,r%u", rA & 0xf, rD);
            break;
        }
        if (xo == 0x0f2) {
            snprintf(buf, sizeof(buf), "mtsrin r%u,r%u", rD, rB);
            break;
        }
        if (xo == 0x000) {
            snprintf(buf, sizeof(buf), "cmpw cr%u,r%u,r%u", rD >> 2, rA, rB);
            break;
        }
        if (xo == 0x004) {
            snprintf(buf, sizeof(buf), "tw %u,r%u,r%u", rD, rA, rB);
            break;
        }
        if (xo == 0x020) {
            snprintf(buf, sizeof(buf), "cmplw cr%u,r%u,r%u", rD >> 2, rA, rB);
            break;
        }
        if (xo == 0x090) {
            snprintf(buf, sizeof(buf), "mtcrf 0x%02x,r%u", (insn >> 12) & 0xff, rD);
            break;
        }
        if (xo == 0x136) {
            snprintf(buf, sizeof(buf), "eciwx r%u,r%u,r%u", rD, rA, rB);
            break;
        }
        if (xo == 0x1b6) {
            snprintf(buf, sizeof(buf), "ecowx r%u,r%u,r%u", rD, rA, rB);
            break;
        }
        if (xo == 0x0a5) {
            snprintf(buf, sizeof(buf), "lswi r%u,r%u,%u", rD, rA, rB);
            break;
        }
        if (xo == 0x255) {
            snprintf(buf, sizeof(buf), "stswi r%u,r%u,%u", rD, rA, rB);
            break;
        }
        if (xo == 0x053) {
            snprintf(buf, sizeof(buf), "mfmsr r%u", rD);
            break;
        }
        if (xo == 0x153) {
            snprintf(buf, sizeof(buf), "mfspr r%u,%s", rD, spr_name(spr_field(insn)));
            break;
        }
        if (xo == 0x1d3) {
            snprintf(buf, sizeof(buf), "mtspr %s,r%u", spr_name(spr_field(insn)), rD);
            break;
        }
        if (xo == 0x338) {
            snprintf(buf, sizeof(buf), "srawi%s r%u,r%u,%u", rec, rA, rD, rB);
            break;
        }
        if (xo == 0x253) {
            snprintf(buf, sizeof(buf), "mfsr r%u,sr%u", rD, rA & 0xf);
            break;
        }
        if (xo == 0x293) {
            snprintf(buf, sizeof(buf), "mfsrin r%u,r%u", rD, rB);
            break;
        }

        const xop_entry *e = NULL;
        for (size_t i = 0; i < sizeof(k_xop) / sizeof(k_xop[0]); i++) {
            if (k_xop[i].xo == xo) { e = &k_xop[i]; break; }
        }
        if (!e) { known = 0; break; }

        /* Preserve the compatibility spelling stwcx.. when the record bit is set. */
        const char *xrec = (insn & 1) ? "." : "";

        switch (e->form) {
        case 0:   /* rD,rA,rB */
            snprintf(buf, sizeof(buf), "%s%s r%u,r%u,r%u", e->name, xrec, rD, rA, rB);
            break;
        case 1:   /* rA,rD,rB */
            snprintf(buf, sizeof(buf), "%s%s r%u,r%u,r%u", e->name, xrec, rA, rD, rB);
            break;
        case 2:   /* rA,rD */
            snprintf(buf, sizeof(buf), "%s%s r%u,r%u", e->name, xrec, rA, rD);
            break;
        case 3:   /* rD,rA */
            snprintf(buf, sizeof(buf), "%s%s r%u,r%u", e->name, xrec, rD, rA);
            break;
        case 4:   /* No operands. */
            snprintf(buf, sizeof(buf), "%s", e->name);
            break;
        case 5:   /* Cache operands: rA and rB. */
            snprintf(buf, sizeof(buf), "%s r%u,r%u", e->name, rA, rB);
            break;
        default:
            known = 0;
            break;
        }
        break;
    }

    /* Integer loads and stores */
    case 0x20: snprintf(buf, sizeof(buf), "lwz r%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x21: snprintf(buf, sizeof(buf), "lwzu r%u,%d(r%u)", rD, (int)simm, rA); break;
    case 0x22: snprintf(buf, sizeof(buf), "lbz r%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x23: snprintf(buf, sizeof(buf), "lbzu r%u,%d(r%u)", rD, (int)simm, rA); break;
    case 0x24: snprintf(buf, sizeof(buf), "stw r%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x25: snprintf(buf, sizeof(buf), "stwu r%u,%d(r%u)", rD, (int)simm, rA); break;
    case 0x26: snprintf(buf, sizeof(buf), "stb r%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x27: snprintf(buf, sizeof(buf), "stbu r%u,%d(r%u)", rD, (int)simm, rA); break;
    case 0x28: snprintf(buf, sizeof(buf), "lhz r%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x29: snprintf(buf, sizeof(buf), "lhzu r%u,%d(r%u)", rD, (int)simm, rA); break;
    case 0x2a: snprintf(buf, sizeof(buf), "lha r%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x2b: snprintf(buf, sizeof(buf), "lhau r%u,%d(r%u)", rD, (int)simm, rA); break;
    case 0x2c: snprintf(buf, sizeof(buf), "sth r%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x2d: snprintf(buf, sizeof(buf), "sthu r%u,%d(r%u)", rD, (int)simm, rA); break;
    case 0x2e: snprintf(buf, sizeof(buf), "lmw r%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x2f: snprintf(buf, sizeof(buf), "stmw r%u,%d(r%u)", rD, (int)simm, rA); break;

    /* Floating-point loads and stores */
    case 0x30: snprintf(buf, sizeof(buf), "lfs f%u,%d(r%u)",   rD, (int)simm, rA); break;
    case 0x31: snprintf(buf, sizeof(buf), "lfsu f%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x32: snprintf(buf, sizeof(buf), "lfd f%u,%d(r%u)",   rD, (int)simm, rA); break;
    case 0x33: snprintf(buf, sizeof(buf), "lfdu f%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x34: snprintf(buf, sizeof(buf), "stfs f%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x35: snprintf(buf, sizeof(buf), "stfsu f%u,%d(r%u)", rD, (int)simm, rA); break;
    case 0x36: snprintf(buf, sizeof(buf), "stfd f%u,%d(r%u)",  rD, (int)simm, rA); break;
    case 0x37: snprintf(buf, sizeof(buf), "stfdu f%u,%d(r%u)", rD, (int)simm, rA); break;

    case 0x3f: {
        const uint32_t xo5 = (insn >> 1) & 0x1f;
        const char *frec = (insn & 1) ? "." : "";
        switch (xo5) {
        case 0x12: snprintf(buf, sizeof(buf), "fdiv%s f%u,f%u,f%u", frec, rD, rA, rB); break;
        case 0x14: snprintf(buf, sizeof(buf), "fsub%s f%u,f%u,f%u", frec, rD, rA, rB); break;
        case 0x15: snprintf(buf, sizeof(buf), "fadd%s f%u,f%u,f%u", frec, rD, rA, rB); break;
        case 0x16: snprintf(buf, sizeof(buf), "fsqrt%s f%u,f%u",    frec, rD, rB); break;
        case 0x17: snprintf(buf, sizeof(buf), "fsel%s f%u,f%u,f%u,f%u", frec,
                            rD, rA, (insn >> 6) & 0x1f, rB); break;
        case 0x18: snprintf(buf, sizeof(buf), "fres%s f%u,f%u",     frec, rD, rB); break;
        case 0x19: snprintf(buf, sizeof(buf), "fmul%s f%u,f%u,f%u",  frec, rD, rA, (insn >> 6) & 0x1f); break;
        case 0x1a: snprintf(buf, sizeof(buf), "frsqrte%s f%u,f%u",  frec, rD, rB); break;
        case 0x1c: snprintf(buf, sizeof(buf), "fmsub%s f%u,f%u,f%u,f%u", frec,
                            rD, rA, (insn >> 6) & 0x1f, rB); break;
        case 0x1d: snprintf(buf, sizeof(buf), "fmadd%s f%u,f%u,f%u,f%u", frec,
                            rD, rA, (insn >> 6) & 0x1f, rB); break;
        case 0x1e: snprintf(buf, sizeof(buf), "fnmsub%s f%u,f%u,f%u,f%u", frec,
                            rD, rA, (insn >> 6) & 0x1f, rB); break;
        case 0x1f: snprintf(buf, sizeof(buf), "fnmadd%s f%u,f%u,f%u,f%u", frec,
                            rD, rA, (insn >> 6) & 0x1f, rB); break;
        default: {
            const uint32_t xo = (insn >> 1) & 0x3ff;
            switch (xo) {
            case 0x108: snprintf(buf, sizeof(buf), "fabs%s f%u,f%u",    frec, rD, rB); break;
            case 0x000: snprintf(buf, sizeof(buf), "fcmpu cr%u,f%u,f%u", rD >> 2, rA, rB); break;
            case 0x00c: snprintf(buf, sizeof(buf), "frsp%s f%u,f%u",    frec, rD, rB); break;
            case 0x00e: snprintf(buf, sizeof(buf), "fctiw%s f%u,f%u",   frec, rD, rB); break;
            case 0x00f: snprintf(buf, sizeof(buf), "fctiwz%s f%u,f%u",  frec, rD, rB); break;
            case 0x020: snprintf(buf, sizeof(buf), "fcmpo cr%u,f%u,f%u", rD >> 2, rA, rB); break;
            case 0x026: snprintf(buf, sizeof(buf), "mtfsb1%s %u",       frec, rD); break;
            case 0x028: snprintf(buf, sizeof(buf), "fneg%s f%u,f%u",    frec, rD, rB); break;
            case 0x040: snprintf(buf, sizeof(buf), "mcrfs cr%u,cr%u",   rD >> 2, rA >> 2); break;
            case 0x046: snprintf(buf, sizeof(buf), "mtfsb0%s %u",       frec, rD); break;
            case 0x048: snprintf(buf, sizeof(buf), "fmr%s f%u,f%u",     frec, rD, rB); break;
            case 0x086: snprintf(buf, sizeof(buf), "mtfsfi%s cr%u,%u",  frec, rD >> 2, (insn >> 12) & 0xf); break;
            case 0x088: snprintf(buf, sizeof(buf), "fnabs%s f%u,f%u",   frec, rD, rB); break;
            case 0x247: snprintf(buf, sizeof(buf), "mffs%s f%u",        frec, rD); break;
            case 0x2c7: snprintf(buf, sizeof(buf), "mtfsf%s 0x%02x,f%u", frec, (insn >> 17) & 0xff, rB); break;
            default: known = 0; break;
            }
            break;
        }
        }
        break;
    }

    default:
        known = 0;
        break;
    }

    if (!known)
        snprintf(buf, sizeof(buf), ".long 0x%08x", insn);

    size_t n = strlen(buf);
    if (n >= out_len) n = out_len - 1;
    memcpy(out, buf, n);
    out[n] = '\0';
    return (int)n;
}
