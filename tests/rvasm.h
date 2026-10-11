/*
 * rvasm.h - a tiny RV32IM_Zicsr assembler for building test programs.
 *
 * Each function returns one 32-bit instruction word. The format encoders
 * are the inverse of emu/decode.h, and test_exec.c checks them against
 * words produced by llvm-mc, so a test program means what it says.
 */
#ifndef TT_RVASM_H
#define TT_RVASM_H

#include <stdint.h>

/* Register numbers by ABI name. */
enum {
    ZERO = 0, RA = 1, SP = 2, GP = 3, TP = 4, T0 = 5, T1 = 6, T2 = 7,
    S0 = 8, S1 = 9, A0 = 10, A1 = 11, A2 = 12, A3 = 13, A4 = 14, A5 = 15,
    A6 = 16, A7 = 17, T3 = 28, T4 = 29, T5 = 30, T6 = 31
};

/* The six formats. imm is a signed byte offset / value. */
uint32_t rv_r(uint32_t funct7, uint32_t rs2, uint32_t rs1, uint32_t funct3,
              uint32_t rd, uint32_t opcode);
uint32_t rv_i(int32_t imm, uint32_t rs1, uint32_t funct3, uint32_t rd,
              uint32_t opcode);
uint32_t rv_s(int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t funct3,
              uint32_t opcode);
uint32_t rv_b(int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t funct3);
uint32_t rv_u(uint32_t imm20, uint32_t rd, uint32_t opcode);
uint32_t rv_j(int32_t imm, uint32_t rd);

/* Instructions used by the tests. */
uint32_t rv_addi(uint32_t rd, uint32_t rs1, int32_t imm);
uint32_t rv_alu(const char *op, uint32_t rd, uint32_t rs1, uint32_t rs2);
uint32_t rv_alui(const char *op, uint32_t rd, uint32_t rs1, int32_t imm);
uint32_t rv_load(const char *op, uint32_t rd, uint32_t rs1, int32_t imm);
uint32_t rv_store(const char *op, uint32_t rs2, uint32_t rs1, int32_t imm);
uint32_t rv_branch(const char *op, uint32_t rs1, uint32_t rs2, int32_t imm);
uint32_t rv_lui(uint32_t rd, uint32_t imm20);
uint32_t rv_auipc(uint32_t rd, uint32_t imm20);
uint32_t rv_jal(uint32_t rd, int32_t imm);
uint32_t rv_jalr(uint32_t rd, uint32_t rs1, int32_t imm);
uint32_t rv_csr(const char *op, uint32_t rd, uint32_t csr, uint32_t rs1);

#define RV_ECALL  0x00000073u
#define RV_EBREAK 0x00100073u
#define RV_MRET   0x30200073u
#define RV_WFI    0x10500073u
#define RV_NOP    0x00000013u /* addi x0, x0, 0 */

#endif /* TT_RVASM_H */
