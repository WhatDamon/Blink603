/* PowerPC disassembly for the trace, ROM trace and memory dump outputs. */

#ifndef BEBOX_PPC_DISASM_H
#define BEBOX_PPC_DISASM_H

#include <stdint.h>
#include <stddef.h>

/* Format one instruction, falling back to a .long directive for an unknown opcode.
 * Return the formatted length excluding the terminating NUL. */
int ppc_disasm(uint32_t pc, uint32_t insn, char *out, size_t out_len);

/* Maximum space needed for one instruction, including the terminating NUL. */
#define PPC_DISASM_MAX 96

#endif /* BEBOX_PPC_DISASM_H */
