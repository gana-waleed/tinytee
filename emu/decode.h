/*
 * decode.h - pull fields and immediates out of a 32-bit RV32 instruction.
 *
 * Every RV32I instruction is 32 bits and uses one of six formats:
 *
 *   31        25 24   20 19   15 14  12 11         7 6      0
 *  |  funct7    |  rs2  |  rs1  |funct3|     rd      | opcode |  R-type
 *  |      imm[11:0]     |  rs1  |funct3|     rd      | opcode |  I-type
 *  | imm[11:5]  |  rs2  |  rs1  |funct3|  imm[4:0]   | opcode |  S-type
 *  |imm[12|10:5]|  rs2  |  rs1  |funct3| imm[4:1|11] | opcode |  B-type
 *  |            imm[31:12]             |     rd      | opcode |  U-type
 *  |      imm[20|10:1|11|19:12]        |     rd      | opcode |  J-type
 *
 * The register fields (rd, rs1, rs2) are always in the same place, so the
 * hardware can read the register file before it even knows the format.
 * The immediate bits are scrambled in B and J so that bit 31 is ALWAYS the
 * sign bit and most other bits sit at the same position in every format:
 * that keeps the sign-extension and immediate multiplexers small in
 * silicon. Software pays for it with the shuffling below.
 *
 * Everything is a static inline function: the compiler turns each one into
 * a couple of shifts and masks, and unit tests can call them directly.
 */
#ifndef TT_DECODE_H
#define TT_DECODE_H

#include <stdint.h>

/* Sign-extend the low `bits` bits of v to 32 bits.
 * The XOR/subtract trick is plain unsigned arithmetic, so it is fully
 * defined C (casting to a signed type and shifting right is not: right
 * shifts of negative numbers are implementation-defined in C99). */
static inline uint32_t tt_sext(uint32_t v, unsigned bits)
{
    uint32_t sign = 1u << (bits - 1u);
    uint32_t mask = (bits == 32u) ? 0xFFFFFFFFu : ((1u << bits) - 1u);

    v &= mask;
    return (v ^ sign) - sign;
}

static inline uint32_t tt_opcode(uint32_t insn) { return insn & 0x7Fu; }
static inline uint32_t tt_rd(uint32_t insn)     { return (insn >> 7) & 0x1Fu; }
static inline uint32_t tt_funct3(uint32_t insn) { return (insn >> 12) & 0x7u; }
static inline uint32_t tt_rs1(uint32_t insn)    { return (insn >> 15) & 0x1Fu; }
static inline uint32_t tt_rs2(uint32_t insn)    { return (insn >> 20) & 0x1Fu; }
static inline uint32_t tt_funct7(uint32_t insn) { return insn >> 25; }

/* I-type: imm[11:0] = insn[31:20]. Used by loads, OP-IMM, jalr. */
static inline uint32_t tt_imm_i(uint32_t insn)
{
    return tt_sext(insn >> 20, 12);
}

/* S-type: the immediate is split around rs2 so rs1/rs2 stay in place. */
static inline uint32_t tt_imm_s(uint32_t insn)
{
    uint32_t imm = ((insn >> 25) << 5) |     /* imm[11:5] */
                   ((insn >> 7) & 0x1Fu);    /* imm[4:0]  */
    return tt_sext(imm, 12);
}

/* B-type: branch offsets are multiples of 2, so imm[0] is not stored. */
static inline uint32_t tt_imm_b(uint32_t insn)
{
    uint32_t imm = ((insn >> 31) & 0x1u) << 12 |  /* imm[12]   */
                   ((insn >> 7) & 0x1u) << 11 |   /* imm[11]   */
                   ((insn >> 25) & 0x3Fu) << 5 |  /* imm[10:5] */
                   ((insn >> 8) & 0xFu) << 1;     /* imm[4:1]  */
    return tt_sext(imm, 13);
}

/* U-type: the upper 20 bits, low 12 bits zero (lui, auipc). */
static inline uint32_t tt_imm_u(uint32_t insn)
{
    return insn & 0xFFFFF000u;
}

/* J-type: jal offsets, +/- 1 MiB, multiples of 2. */
static inline uint32_t tt_imm_j(uint32_t insn)
{
    uint32_t imm = ((insn >> 31) & 0x1u) << 20 |   /* imm[20]    */
                   ((insn >> 12) & 0xFFu) << 12 |  /* imm[19:12] */
                   ((insn >> 20) & 0x1u) << 11 |   /* imm[11]    */
                   ((insn >> 21) & 0x3FFu) << 1;   /* imm[10:1]  */
    return tt_sext(imm, 21);
}

/* CSR instructions keep the 12-bit CSR address where imm[11:0] would be. */
static inline uint32_t tt_csr_addr(uint32_t insn)
{
    return insn >> 20;
}

#endif /* TT_DECODE_H */
