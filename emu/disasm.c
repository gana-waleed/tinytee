/*
 * disasm.c - turns instruction words back into assembly text.
 *
 * Table-driven: for most opcodes funct3 (and sometimes funct7) simply
 * indexes a table of mnemonics. A NULL entry is an encoding that does not
 * exist, printed as "unknown" (the CPU raises illegal instruction there).
 */
#include "disasm.h"

#include <stdio.h>

#include "decode.h"
#include "riscv.h"

static const char *const tt_abi_names[32] = {
    "zero", "ra", "sp", "gp", "tp", "t0", "t1", "t2",
    "s0",   "s1", "a0", "a1", "a2", "a3", "a4", "a5",
    "a6",   "a7", "s2", "s3", "s4", "s5", "s6", "s7",
    "s8",   "s9", "s10", "s11", "t3", "t4", "t5", "t6"
};

static const char *const tt_branch_ops[8] = {
    "beq", "bne", NULL, NULL, "blt", "bge", "bltu", "bgeu"
};
static const char *const tt_load_ops[8] = {
    "lb", "lh", "lw", NULL, "lbu", "lhu", NULL, NULL
};
static const char *const tt_store_ops[8] = {
    "sb", "sh", "sw", NULL, NULL, NULL, NULL, NULL
};
static const char *const tt_imm_ops[8] = {
    "addi", NULL, "slti", "sltiu", "xori", NULL, "ori", "andi"
};
static const char *const tt_reg_ops[8] = {
    "add", "sll", "slt", "sltu", "xor", "srl", "or", "and"
};
static const char *const tt_mul_ops[8] = {
    "mul", "mulh", "mulhsu", "mulhu", "div", "divu", "rem", "remu"
};
static const char *const tt_csr_ops[8] = {
    NULL, "csrrw", "csrrs", "csrrc", NULL, "csrrwi", "csrrsi", "csrrci"
};

typedef struct {
    uint32_t addr;
    const char *name;
} tt_csr_name_t;

static const tt_csr_name_t tt_csr_names[] = {
    { CSR_MSTATUS, "mstatus" },   { CSR_MISA, "misa" },
    { CSR_MIE, "mie" },           { CSR_MTVEC, "mtvec" },
    { CSR_MCOUNTEREN, "mcounteren" }, { CSR_MSCRATCH, "mscratch" },
    { CSR_MEPC, "mepc" },         { CSR_MCAUSE, "mcause" },
    { CSR_MTVAL, "mtval" },       { CSR_MIP, "mip" },
    { CSR_PMPCFG0, "pmpcfg0" },   { CSR_PMPCFG0 + 1, "pmpcfg1" },
    { CSR_PMPCFG0 + 2, "pmpcfg2" }, { CSR_PMPCFG0 + 3, "pmpcfg3" },
    { CSR_MCYCLE, "mcycle" },     { CSR_MINSTRET, "minstret" },
    { CSR_MCYCLEH, "mcycleh" },   { CSR_MINSTRETH, "minstreth" },
    { CSR_CYCLE, "cycle" },       { CSR_TIME, "time" },
    { CSR_INSTRET, "instret" },   { CSR_MHARTID, "mhartid" }
};

const char *tt_reg_name(uint32_t reg)
{
    return tt_abi_names[reg & 31u];
}

/* Signed value of a 32-bit immediate, for printing. */
static long tt_simm(uint32_t v)
{
    return (v & 0x80000000u) ? -(long)(~v) - 1 : (long)v;
}

static void tt_csr_text(uint32_t addr, char *out, size_t size)
{
    size_t i;

    for (i = 0; i < sizeof tt_csr_names / sizeof tt_csr_names[0]; i++) {
        if (tt_csr_names[i].addr == addr) {
            snprintf(out, size, "%s", tt_csr_names[i].name);
            return;
        }
    }
    if (addr - CSR_PMPADDR0 < 16u) {
        snprintf(out, size, "pmpaddr%lu", (unsigned long)(addr - CSR_PMPADDR0));
    } else {
        snprintf(out, size, "0x%03lx", (unsigned long)addr);
    }
}

static void tt_disasm_op(uint32_t insn, char *buf, size_t size)
{
    uint32_t funct3 = tt_funct3(insn);
    uint32_t funct7 = tt_funct7(insn);
    const char *op = NULL;

    if (funct7 == 0x00) {
        op = tt_reg_ops[funct3];
    } else if (funct7 == 0x01) {
        op = tt_mul_ops[funct3];
    } else if (funct7 == 0x20 && funct3 == 0) {
        op = "sub";
    } else if (funct7 == 0x20 && funct3 == 5) {
        op = "sra";
    }
    if (op == NULL) {
        snprintf(buf, size, "unknown");
        return;
    }
    snprintf(buf, size, "%s %s, %s, %s", op, tt_reg_name(tt_rd(insn)),
             tt_reg_name(tt_rs1(insn)), tt_reg_name(tt_rs2(insn)));
}

static void tt_disasm_op_imm(uint32_t insn, char *buf, size_t size)
{
    uint32_t funct3 = tt_funct3(insn);
    uint32_t funct7 = tt_funct7(insn);
    const char *rd = tt_reg_name(tt_rd(insn));
    const char *rs1 = tt_reg_name(tt_rs1(insn));
    const char *op = NULL;

    if (funct3 == 1 && funct7 == 0x00) {
        op = "slli";
    } else if (funct3 == 5 && funct7 == 0x00) {
        op = "srli";
    } else if (funct3 == 5 && funct7 == 0x20) {
        op = "srai";
    }
    if (op != NULL) {
        snprintf(buf, size, "%s %s, %s, %lu", op, rd, rs1,
                 (unsigned long)tt_rs2(insn));
    } else if (tt_imm_ops[funct3] != NULL) {
        snprintf(buf, size, "%s %s, %s, %ld", tt_imm_ops[funct3], rd, rs1,
                 tt_simm(tt_imm_i(insn)));
    } else {
        snprintf(buf, size, "unknown");
    }
}

static void tt_disasm_system(uint32_t insn, char *buf, size_t size)
{
    const char *op = tt_csr_ops[tt_funct3(insn)];
    char csr[16];

    switch (insn) {
    case INSN_ECALL:  snprintf(buf, size, "ecall"); return;
    case INSN_EBREAK: snprintf(buf, size, "ebreak"); return;
    case INSN_MRET:   snprintf(buf, size, "mret"); return;
    case INSN_WFI:    snprintf(buf, size, "wfi"); return;
    default: break;
    }
    if (op == NULL) {
        snprintf(buf, size, "unknown");
        return;
    }
    tt_csr_text(tt_csr_addr(insn), csr, sizeof csr);
    if (tt_funct3(insn) & 4u) {
        snprintf(buf, size, "%s %s, %s, %lu", op, tt_reg_name(tt_rd(insn)),
                 csr, (unsigned long)tt_rs1(insn));
    } else {
        snprintf(buf, size, "%s %s, %s, %s", op, tt_reg_name(tt_rd(insn)),
                 csr, tt_reg_name(tt_rs1(insn)));
    }
}

void tt_disasm(uint32_t insn, uint32_t pc, char *buf, size_t size)
{
    uint32_t funct3 = tt_funct3(insn);
    const char *rd = tt_reg_name(tt_rd(insn));
    const char *rs1 = tt_reg_name(tt_rs1(insn));
    const char *rs2 = tt_reg_name(tt_rs2(insn));
    const char *op;

    switch (tt_opcode(insn)) {
    case OP_LUI:
        snprintf(buf, size, "lui %s, 0x%lx", rd,
                 (unsigned long)(tt_imm_u(insn) >> 12));
        return;
    case OP_AUIPC:
        snprintf(buf, size, "auipc %s, 0x%lx", rd,
                 (unsigned long)(tt_imm_u(insn) >> 12));
        return;
    case OP_JAL:
        snprintf(buf, size, "jal %s, 0x%08lx", rd,
                 (unsigned long)(pc + tt_imm_j(insn)));
        return;
    case OP_JALR:
        snprintf(buf, size, "jalr %s, %ld(%s)", rd, tt_simm(tt_imm_i(insn)),
                 rs1);
        return;
    case OP_BRANCH:
        op = tt_branch_ops[funct3];
        if (op != NULL) {
            snprintf(buf, size, "%s %s, %s, 0x%08lx", op, rs1, rs2,
                     (unsigned long)(pc + tt_imm_b(insn)));
            return;
        }
        break;
    case OP_LOAD:
        op = tt_load_ops[funct3];
        if (op != NULL) {
            snprintf(buf, size, "%s %s, %ld(%s)", op, rd,
                     tt_simm(tt_imm_i(insn)), rs1);
            return;
        }
        break;
    case OP_STORE:
        op = tt_store_ops[funct3];
        if (op != NULL) {
            snprintf(buf, size, "%s %s, %ld(%s)", op, rs2,
                     tt_simm(tt_imm_s(insn)), rs1);
            return;
        }
        break;
    case OP_OP_IMM:
        tt_disasm_op_imm(insn, buf, size);
        return;
    case OP_OP:
        tt_disasm_op(insn, buf, size);
        return;
    case OP_MISC_MEM:
        if (funct3 <= 1) {
            snprintf(buf, size, funct3 == 0 ? "fence" : "fence.i");
            return;
        }
        break;
    case OP_SYSTEM:
        tt_disasm_system(insn, buf, size);
        return;
    default:
        break;
    }
    snprintf(buf, size, "unknown");
}
