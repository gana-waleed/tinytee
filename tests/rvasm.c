/*
 * rvasm.c - instruction encoders for the tests (see rvasm.h).
 */
#include "rvasm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "riscv.h"

uint32_t rv_r(uint32_t funct7, uint32_t rs2, uint32_t rs1, uint32_t funct3,
              uint32_t rd, uint32_t opcode)
{
    return funct7 << 25 | rs2 << 20 | rs1 << 15 | funct3 << 12 | rd << 7 |
           opcode;
}

uint32_t rv_i(int32_t imm, uint32_t rs1, uint32_t funct3, uint32_t rd,
              uint32_t opcode)
{
    return ((uint32_t)imm & 0xFFFu) << 20 | rs1 << 15 | funct3 << 12 |
           rd << 7 | opcode;
}

uint32_t rv_s(int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t funct3,
              uint32_t opcode)
{
    uint32_t u = (uint32_t)imm;

    return ((u >> 5) & 0x7Fu) << 25 | rs2 << 20 | rs1 << 15 |
           funct3 << 12 | (u & 0x1Fu) << 7 | opcode;
}

uint32_t rv_b(int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t funct3)
{
    uint32_t u = (uint32_t)imm;

    return ((u >> 12) & 1u) << 31 | ((u >> 5) & 0x3Fu) << 25 | rs2 << 20 |
           rs1 << 15 | funct3 << 12 | ((u >> 1) & 0xFu) << 8 |
           ((u >> 11) & 1u) << 7 | OP_BRANCH;
}

uint32_t rv_u(uint32_t imm20, uint32_t rd, uint32_t opcode)
{
    return (imm20 & 0xFFFFFu) << 12 | rd << 7 | opcode;
}

uint32_t rv_j(int32_t imm, uint32_t rd)
{
    uint32_t u = (uint32_t)imm;

    return ((u >> 20) & 1u) << 31 | ((u >> 1) & 0x3FFu) << 21 |
           ((u >> 11) & 1u) << 20 | ((u >> 12) & 0xFFu) << 12 | rd << 7 |
           OP_JAL;
}

/* Look a mnemonic up in a table; the index is its funct3 (or code). */
static uint32_t rv_lookup(const char *op, const char *const *names,
                          unsigned count)
{
    unsigned i;

    for (i = 0; i < count; i++) {
        if (names[i] != NULL && strcmp(names[i], op) == 0) {
            return i;
        }
    }
    fprintf(stderr, "rvasm: unknown mnemonic '%s'\n", op);
    exit(2);
}

uint32_t rv_addi(uint32_t rd, uint32_t rs1, int32_t imm)
{
    return rv_i(imm, rs1, 0, rd, OP_OP_IMM);
}

/* Register-register ops: index = funct3, plus funct7 variants. */
uint32_t rv_alu(const char *op, uint32_t rd, uint32_t rs1, uint32_t rs2)
{
    static const char *const base[8] = {
        "add", "sll", "slt", "sltu", "xor", "srl", "or", "and"
    };
    static const char *const mul[8] = {
        "mul", "mulh", "mulhsu", "mulhu", "div", "divu", "rem", "remu"
    };
    unsigned i;

    if (strcmp(op, "sub") == 0) {
        return rv_r(0x20, rs2, rs1, 0, rd, OP_OP);
    }
    if (strcmp(op, "sra") == 0) {
        return rv_r(0x20, rs2, rs1, 5, rd, OP_OP);
    }
    for (i = 0; i < 8; i++) {
        if (strcmp(op, mul[i]) == 0) {
            return rv_r(0x01, rs2, rs1, i, rd, OP_OP);
        }
    }
    return rv_r(0x00, rs2, rs1, rv_lookup(op, base, 8), rd, OP_OP);
}

/* Register-immediate ops. For shifts imm is the shift amount. */
uint32_t rv_alui(const char *op, uint32_t rd, uint32_t rs1, int32_t imm)
{
    static const char *const names[8] = {
        "addi", "slli", "slti", "sltiu", "xori", "srli", "ori", "andi"
    };

    if (strcmp(op, "srai") == 0) {
        return rv_i(0x400 | (imm & 0x1F), rs1, 5, rd, OP_OP_IMM);
    }
    return rv_i(imm, rs1, rv_lookup(op, names, 8), rd, OP_OP_IMM);
}

uint32_t rv_load(const char *op, uint32_t rd, uint32_t rs1, int32_t imm)
{
    static const char *const names[8] = {
        "lb", "lh", "lw", NULL, "lbu", "lhu", NULL, NULL
    };

    return rv_i(imm, rs1, rv_lookup(op, names, 8), rd, OP_LOAD);
}

uint32_t rv_store(const char *op, uint32_t rs2, uint32_t rs1, int32_t imm)
{
    static const char *const names[3] = { "sb", "sh", "sw" };

    return rv_s(imm, rs2, rs1, rv_lookup(op, names, 3), OP_STORE);
}

uint32_t rv_branch(const char *op, uint32_t rs1, uint32_t rs2, int32_t imm)
{
    static const char *const names[8] = {
        "beq", "bne", NULL, NULL, "blt", "bge", "bltu", "bgeu"
    };

    return rv_b(imm, rs2, rs1, rv_lookup(op, names, 8));
}

uint32_t rv_lui(uint32_t rd, uint32_t imm20)
{
    return rv_u(imm20, rd, OP_LUI);
}

uint32_t rv_auipc(uint32_t rd, uint32_t imm20)
{
    return rv_u(imm20, rd, OP_AUIPC);
}

uint32_t rv_jal(uint32_t rd, int32_t imm)
{
    return rv_j(imm, rd);
}

uint32_t rv_jalr(uint32_t rd, uint32_t rs1, int32_t imm)
{
    return rv_i(imm, rs1, 0, rd, OP_JALR);
}

/* csrrw/csrrs/csrrc take a register in rs1; the "i" forms a 5-bit zimm. */
uint32_t rv_csr(const char *op, uint32_t rd, uint32_t csr, uint32_t rs1)
{
    static const char *const names[8] = {
        NULL, "csrrw", "csrrs", "csrrc", NULL, "csrrwi", "csrrsi", "csrrci"
    };

    return rv_i((int32_t)csr, rs1, rv_lookup(op, names, 8), rd, OP_SYSTEM);
}
