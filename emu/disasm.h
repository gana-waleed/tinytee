/*
 * disasm.h - a compact RV32IM_Zicsr disassembler for --trace.
 */
#ifndef TT_DISASM_H
#define TT_DISASM_H

#include <stddef.h>
#include <stdint.h>

/* Write the assembly text of `insn` (located at `pc`, used to print
 * absolute branch/jump targets) into buf, e.g. "addi sp, sp, -16".
 * Unknown encodings print as "unknown". Always NUL-terminates. */
void tt_disasm(uint32_t insn, uint32_t pc, char *buf, size_t size);

/* ABI name of register x0..x31 ("zero", "ra", "sp", ...). */
const char *tt_reg_name(uint32_t reg);

#endif /* TT_DISASM_H */
