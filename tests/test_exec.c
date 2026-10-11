/*
 * test_exec.c - instruction decode and execute, one class at a time.
 */
#include "harness.h"
#include "decode.h"
#include "rvasm.h"

/* Execute one ALU-style instruction with a1 = a, a2 = b; return a0. */
static uint32_t run2(uint32_t insn, uint32_t a, uint32_t b)
{
    tt_machine_t m;
    uint32_t result;

    tt_machine_init(&m);
    m.cpu.x[A1] = a;
    m.cpu.x[A2] = b;
    tt_machine_exec(&m, insn);
    result = m.cpu.x[A0];
    tt_machine_free(&m);
    return result;
}

static uint32_t alu(const char *op, uint32_t a, uint32_t b)
{
    return run2(rv_alu(op, A0, A1, A2), a, b);
}

static uint32_t alui(const char *op, uint32_t a, int32_t imm)
{
    return run2(rv_alui(op, A0, A1, imm), a, 0);
}

/* ---- Encoding / decoding ------------------------------------------------ */

static void test_encoder_matches_llvm_mc(void)
{
    /* Reference words produced by:
     *   llvm-mc --triple=riscv32 -mattr=+m,+zicsr --show-encoding */
    TT_CHECK_EQ(rv_addi(RA, ZERO, -1), 0xfff00093u);
    TT_CHECK_EQ(rv_store("sw", A0, SP, -4), 0xfea12e23u);
    TT_CHECK_EQ(rv_branch("beq", A0, A1, -8), 0xfeb50ce3u);
    TT_CHECK_EQ(rv_jal(RA, 2048), 0x001000efu);
    TT_CHECK_EQ(rv_jal(ZERO, -1048576), 0x8000006fu);
    TT_CHECK_EQ(rv_lui(A0, 0x12345), 0x12345537u);
    TT_CHECK_EQ(rv_alui("srai", T0, T1, 31), 0x41f35293u);
    TT_CHECK_EQ(rv_branch("bge", A0, A1, 4094), 0x7eb55fe3u);
    TT_CHECK_EQ(rv_store("sh", T2, S1, 2047), 0x7e749fa3u);
    TT_CHECK_EQ(rv_csr("csrrw", A0, CSR_MSTATUS, A1), 0x30059573u);
    TT_CHECK_EQ(rv_csr("csrrsi", ZERO, CSR_MIE, 8), 0x30446073u);
    TT_CHECK_EQ(rv_alu("mulhsu", A0, A1, A2), 0x02c5a533u);
    TT_CHECK_EQ(rv_load("lhu", A1, A2, -2048), 0x80065583u);
}

static void test_decode_immediates(void)
{
    /* Same llvm-mc words, decoded back: every format, both signs, and the
     * extreme values of each immediate width. */
    TT_CHECK_EQ(tt_imm_i(0xfff00093u), 0xFFFFFFFFu);      /* -1    */
    TT_CHECK_EQ(tt_imm_i(0x80065583u), (uint32_t)-2048);  /* min I */
    TT_CHECK_EQ(tt_imm_s(0xfea12e23u), (uint32_t)-4);
    TT_CHECK_EQ(tt_imm_s(0x7e749fa3u), 2047u);            /* max S */
    TT_CHECK_EQ(tt_imm_b(0xfeb50ce3u), (uint32_t)-8);
    TT_CHECK_EQ(tt_imm_b(0x7eb55fe3u), 4094u);            /* max B */
    TT_CHECK_EQ(tt_imm_j(0x001000efu), 2048u);
    TT_CHECK_EQ(tt_imm_j(0x8000006fu), (uint32_t)-1048576); /* min J */
    TT_CHECK_EQ(tt_imm_u(0x12345537u), 0x12345000u);
    TT_CHECK_EQ(tt_rd(0x30059573u), A0);
    TT_CHECK_EQ(tt_rs1(0x30059573u), A1);
    TT_CHECK_EQ(tt_csr_addr(0x30059573u), CSR_MSTATUS);
    TT_CHECK_EQ(tt_rs2(0x02c5a533u), A2);
    TT_CHECK_EQ(tt_funct7(0x02c5a533u), 1u);
    TT_CHECK_EQ(tt_sext(0x80u, 8), 0xFFFFFF80u);
    TT_CHECK_EQ(tt_sext(0x7Fu, 8), 0x7Fu);
    TT_CHECK_EQ(tt_sext(0xFFFF8000u, 16), 0xFFFF8000u); /* high bits ignored */
}

/* ---- Integer ALU --------------------------------------------------------- */

static void test_alu_arithmetic_and_logic(void)
{
    TT_CHECK_EQ(alu("add", 0xFFFFFFFFu, 1), 0);           /* wraps */
    TT_CHECK_EQ(alu("sub", 0, 1), 0xFFFFFFFFu);
    TT_CHECK_EQ(alu("xor", 0xF0F0F0F0u, 0xFF00FF00u), 0x0FF00FF0u);
    TT_CHECK_EQ(alu("or", 0xF0F0F0F0u, 0x0F000000u), 0xFFF0F0F0u);
    TT_CHECK_EQ(alu("and", 0xF0F0F0F0u, 0xFF00FF00u), 0xF000F000u);
    /* slt is signed, sltu unsigned: -1 < 1 but 0xFFFFFFFF > 1. */
    TT_CHECK_EQ(alu("slt", 0xFFFFFFFFu, 1), 1);
    TT_CHECK_EQ(alu("sltu", 0xFFFFFFFFu, 1), 0);
    TT_CHECK_EQ(alu("slt", 0x80000000u, 0x7FFFFFFFu), 1);
    TT_CHECK_EQ(alu("sltu", 0x80000000u, 0x7FFFFFFFu), 0);
    TT_CHECK_EQ(alui("addi", 5, -6), 0xFFFFFFFFu);
    TT_CHECK_EQ(alui("xori", 0x12345678u, -1), 0xEDCBA987u); /* = not */
    TT_CHECK_EQ(alui("andi", 0xFFFFFFFFu, -2048), 0xFFFFF800u);
    TT_CHECK_EQ(alui("slti", 0xFFFFFFFEu, -1), 1);           /* -2 < -1 */
    /* sltiu sign-extends the immediate FIRST, then compares unsigned:
     * "sltiu rd, rs, -1" is true for everything except 0xFFFFFFFF. */
    TT_CHECK_EQ(alui("sltiu", 0xFFFFFFFEu, -1), 1);
    TT_CHECK_EQ(alui("sltiu", 0xFFFFFFFFu, -1), 0);
    TT_CHECK_EQ(alui("sltiu", 0, 1), 1);                     /* seqz */
}

static void test_shifts(void)
{
    /* Register shifts use only the low 5 bits of rs2: shifting by 32 is a
     * shift by 0 and by 33 a shift by 1 (unlike C, where >= 32 is UB). */
    TT_CHECK_EQ(alu("sll", 1, 31), 0x80000000u);
    TT_CHECK_EQ(alu("sll", 1, 32), 1);
    TT_CHECK_EQ(alu("sll", 1, 33), 2);
    TT_CHECK_EQ(alu("srl", 0x80000000u, 31), 1);
    TT_CHECK_EQ(alu("srl", 0x80000000u, 0xFFFFFFE0u), 0x80000000u);
    TT_CHECK_EQ(alu("sra", 0x80000000u, 31), 0xFFFFFFFFu);
    TT_CHECK_EQ(alu("sra", 0x80000000u, 36), 0xF8000000u);
    TT_CHECK_EQ(alu("sra", 0x40000000u, 30), 1);  /* positive: zero fill */
    TT_CHECK_EQ(alui("slli", 3, 4), 48);
    TT_CHECK_EQ(alui("srli", 0xF0000000u, 28), 0xF);
    TT_CHECK_EQ(alui("srai", 0xF0000000u, 28), 0xFFFFFFFFu);
    TT_CHECK_EQ(alui("srai", 0x80000000u, 0), 0x80000000u);
}

static void test_shift_immediate_bit5_is_illegal(void)
{
    tt_machine_t m;
    /* slli a0, a1, 33 would need shamt[5] = 1: reserved on RV32. */
    uint32_t insn = rv_i(33, A1, 1, A0, OP_OP_IMM);

    tt_machine_init(&m);
    m.cpu.x[A0] = 0x1234;
    tt_machine_exec(&m, insn);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_ILLEGAL_INSN);
    TT_CHECK_EQ(m.cpu.mtval, insn);
    TT_CHECK_EQ(m.cpu.x[A0], 0x1234); /* precise: rd untouched */
    tt_machine_free(&m);
}

static void test_x0_is_hardwired_zero(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_exec(&m, rv_addi(ZERO, ZERO, 5));
    TT_CHECK_EQ(m.cpu.x[0], 0);
    tt_machine_exec(&m, rv_lui(ZERO, 0xABCDE));
    TT_CHECK_EQ(m.cpu.x[0], 0);
    /* Reading x0 as a source always gives 0. */
    tt_machine_exec(&m, rv_alu("sub", A0, ZERO, ZERO));
    TT_CHECK_EQ(m.cpu.x[A0], 0);
    /* jal x0 is a plain jump: no link written. */
    tt_machine_exec(&m, rv_jal(ZERO, 8));
    TT_CHECK_EQ(m.cpu.x[0], 0);
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 20u); /* jal at +12, offset 8 */
    tt_machine_free(&m);
}

static void test_lui_auipc(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_exec(&m, rv_lui(A0, 0xFFFFF));
    TT_CHECK_EQ(m.cpu.x[A0], 0xFFFFF000u);
    tt_machine_exec(&m, rv_auipc(A1, 0x1));  /* at pc = base + 4 */
    TT_CHECK_EQ(m.cpu.x[A1], TT_RAM_BASE + 4u + 0x1000u);
    tt_machine_free(&m);
}

/* ---- M extension ------------------------------------------------------------ */

static void test_m_multiply(void)
{
    TT_CHECK_EQ(alu("mul", 7, 6), 42);
    TT_CHECK_EQ(alu("mul", 0xFFFFFFFFu, 0xFFFFFFFFu), 1);         /* -1 * -1 */
    TT_CHECK_EQ(alu("mulh", 0xFFFFFFFFu, 0xFFFFFFFFu), 0);        /* +1 */
    TT_CHECK_EQ(alu("mulhu", 0xFFFFFFFFu, 0xFFFFFFFFu), 0xFFFFFFFEu);
    TT_CHECK_EQ(alu("mulhsu", 0xFFFFFFFFu, 0xFFFFFFFFu), 0xFFFFFFFFu);
    TT_CHECK_EQ(alu("mulh", 0x80000000u, 0x80000000u), 0x40000000u);
    TT_CHECK_EQ(alu("mulhsu", 0x80000000u, 0xFFFFFFFFu), 0x80000000u);
    TT_CHECK_EQ(alu("mulhu", 0x80000000u, 2), 1);
}

static void test_m_divide_rules(void)
{
    /* C99 and RISC-V both truncate toward zero; the remainder takes the
     * sign of the dividend. */
    TT_CHECK_EQ(alu("div", (uint32_t)-7, 2), (uint32_t)-3);
    TT_CHECK_EQ(alu("rem", (uint32_t)-7, 2), (uint32_t)-1);
    TT_CHECK_EQ(alu("divu", (uint32_t)-7, 2), 0x7FFFFFFCu);
    TT_CHECK_EQ(alu("remu", 7, 3), 1);
    /* Division by zero never traps: quotient all ones, remainder = a. */
    TT_CHECK_EQ(alu("div", 12345, 0), 0xFFFFFFFFu);
    TT_CHECK_EQ(alu("divu", 12345, 0), 0xFFFFFFFFu);
    TT_CHECK_EQ(alu("rem", 12345, 0), 12345);
    TT_CHECK_EQ(alu("remu", 0xFFFFFFF0u, 0), 0xFFFFFFF0u);
    /* Signed overflow: -2^31 / -1 does not fit; result is -2^31, rem 0. */
    TT_CHECK_EQ(alu("div", 0x80000000u, 0xFFFFFFFFu), 0x80000000u);
    TT_CHECK_EQ(alu("rem", 0x80000000u, 0xFFFFFFFFu), 0);
    TT_CHECK_EQ(alu("divu", 0x80000000u, 0xFFFFFFFFu), 0);
}

/* ---- Loads and stores ---------------------------------------------------------- */

#define DATA_ADDR (TT_RAM_BASE + 0x1000u)

static uint32_t load(const char *op, uint32_t word, int32_t offset)
{
    tt_machine_t m;
    uint32_t result;

    tt_machine_init(&m);
    tt_machine_write32(&m, DATA_ADDR, word);
    m.cpu.x[A1] = DATA_ADDR;
    tt_machine_exec(&m, rv_load(op, A0, A1, offset));
    result = m.cpu.x[A0];
    tt_machine_free(&m);
    return result;
}

static void test_load_sign_extension(void)
{
    /* Memory is little-endian: byte 0 of 0x80018081 is 0x81. */
    TT_CHECK_EQ(load("lb", 0x80018081u, 0), 0xFFFFFF81u);
    TT_CHECK_EQ(load("lbu", 0x80018081u, 0), 0x81u);
    TT_CHECK_EQ(load("lb", 0x80018081u, 1), 0xFFFFFF80u);
    TT_CHECK_EQ(load("lb", 0x80018081u, 2), 0x01u);
    TT_CHECK_EQ(load("lh", 0x80018081u, 0), 0xFFFF8081u);
    TT_CHECK_EQ(load("lhu", 0x80018081u, 0), 0x8081u);
    TT_CHECK_EQ(load("lh", 0x80018081u, 2), 0xFFFF8001u);
    TT_CHECK_EQ(load("lhu", 0x7FFF0000u, 2), 0x7FFFu);
    TT_CHECK_EQ(load("lw", 0x80018081u, 0), 0x80018081u);
}

static void test_partial_stores(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_write32(&m, DATA_ADDR, 0x11223344u);
    m.cpu.x[A1] = DATA_ADDR;
    m.cpu.x[A2] = 0xAABBCCDDu;
    tt_machine_exec(&m, rv_store("sb", A2, A1, 1));
    TT_CHECK_EQ(tt_machine_read32(&m, DATA_ADDR), 0x1122DD44u);
    tt_machine_exec(&m, rv_store("sh", A2, A1, 2));
    TT_CHECK_EQ(tt_machine_read32(&m, DATA_ADDR), 0xCCDDDD44u);
    tt_machine_exec(&m, rv_store("sw", A2, A1, 0));
    TT_CHECK_EQ(tt_machine_read32(&m, DATA_ADDR), 0xAABBCCDDu);
    tt_machine_free(&m);
}

static void test_misaligned_access_traps(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    m.cpu.x[A0] = 0x5A5A5A5Au;
    m.cpu.x[A1] = DATA_ADDR;
    tt_machine_exec(&m, rv_load("lw", A0, A1, 2));
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_MISALIGNED_LOAD);
    TT_CHECK_EQ(m.cpu.mtval, DATA_ADDR + 2u);
    TT_CHECK_EQ(m.cpu.mepc, TT_RAM_BASE);
    TT_CHECK_EQ(m.cpu.x[A0], 0x5A5A5A5Au); /* precise */
    TT_CHECK_EQ(m.cpu.pc, TT_TEST_MTVEC);

    m.cpu.pc = TT_RAM_BASE;
    tt_machine_exec(&m, rv_store("sh", A0, A1, 1));
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_MISALIGNED_STORE);
    TT_CHECK_EQ(m.cpu.mtval, DATA_ADDR + 1u);

    /* Byte accesses are never misaligned. */
    m.cpu.pc = TT_RAM_BASE;
    m.cpu.mcause = 0;
    tt_machine_exec(&m, rv_load("lbu", A0, A1, 3));
    TT_CHECK_EQ(m.cpu.mcause, 0);
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 4u);
    tt_machine_free(&m);
}

static void test_unmapped_access_faults(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    m.cpu.x[A1] = 0x40000000u; /* nothing lives here */
    tt_machine_exec(&m, rv_load("lw", A0, A1, 0));
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_LOAD_ACCESS_FAULT);
    TT_CHECK_EQ(m.cpu.mtval, 0x40000000u);
    m.cpu.pc = TT_RAM_BASE;
    tt_machine_exec(&m, rv_store("sw", A0, A1, 4));
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_STORE_ACCESS_FAULT);
    TT_CHECK_EQ(m.cpu.mtval, 0x40000004u);
    tt_machine_free(&m);
}

/* ---- Control transfer ---------------------------------------------------------- */

/* Returns the pc after executing `insn` at TT_RAM_BASE with a1 = a,
 * a2 = b. */
static uint32_t branch_target(const char *op, uint32_t a, uint32_t b)
{
    tt_machine_t m;
    uint32_t pc;

    tt_machine_init(&m);
    m.cpu.x[A1] = a;
    m.cpu.x[A2] = b;
    tt_machine_exec(&m, rv_branch(op, A1, A2, 64));
    pc = m.cpu.pc;
    tt_machine_free(&m);
    return pc;
}

static void test_branches(void)
{
    const uint32_t taken = TT_RAM_BASE + 64u;
    const uint32_t not_taken = TT_RAM_BASE + 4u;

    TT_CHECK_EQ(branch_target("beq", 5, 5), taken);
    TT_CHECK_EQ(branch_target("beq", 5, 6), not_taken);
    TT_CHECK_EQ(branch_target("bne", 5, 6), taken);
    TT_CHECK_EQ(branch_target("blt", 0xFFFFFFFFu, 0), taken);     /* -1 < 0 */
    TT_CHECK_EQ(branch_target("bltu", 0xFFFFFFFFu, 0), not_taken);
    TT_CHECK_EQ(branch_target("bge", 0, 0xFFFFFFFFu), taken);
    TT_CHECK_EQ(branch_target("bge", 7, 7), taken);
    TT_CHECK_EQ(branch_target("bgeu", 0, 0xFFFFFFFFu), not_taken);
    TT_CHECK_EQ(branch_target("bgeu", 0xFFFFFFFFu, 0), taken);
}

static void test_misaligned_branch_target(void)
{
    tt_machine_t m;

    /* Taken branch to pc + 6: not 4-byte aligned (no C extension). */
    tt_machine_init(&m);
    tt_machine_exec(&m, rv_branch("beq", ZERO, ZERO, 6));
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_MISALIGNED_FETCH);
    TT_CHECK_EQ(m.cpu.mepc, TT_RAM_BASE);        /* the branch itself */
    TT_CHECK_EQ(m.cpu.mtval, TT_RAM_BASE + 6u);  /* the bad target */

    /* The same branch NOT taken must not trap. */
    m.cpu.pc = TT_RAM_BASE;
    m.cpu.mcause = 0;
    m.cpu.x[A1] = 1;
    tt_machine_exec(&m, rv_branch("beq", ZERO, A1, 6));
    TT_CHECK_EQ(m.cpu.mcause, 0);
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 4u);
    tt_machine_free(&m);
}

static void test_jal_jalr(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_exec(&m, rv_jal(RA, 0x100));
    TT_CHECK_EQ(m.cpu.x[RA], TT_RAM_BASE + 4u);
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 0x100u);

    /* jalr clears bit 0 of the target... */
    m.cpu.x[A1] = TT_RAM_BASE + 0x201u;
    tt_machine_exec(&m, rv_jalr(RA, A1, 0));
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 0x200u);
    TT_CHECK_EQ(m.cpu.x[RA], TT_RAM_BASE + 0x104u);

    /* ...and reads rs1 before writing rd when they are the same register. */
    m.cpu.x[A1] = TT_RAM_BASE + 0x300u;
    tt_machine_exec(&m, rv_jalr(A1, A1, -4));
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 0x2FCu);
    TT_CHECK_EQ(m.cpu.x[A1], TT_RAM_BASE + 0x204u);

    /* Misaligned jalr target (bit 1 set): trap, rd NOT written. */
    m.cpu.x[A1] = TT_RAM_BASE + 0x402u;
    m.cpu.x[A2] = 0xDEADBEEFu;
    tt_machine_exec(&m, rv_jalr(A2, A1, 0));
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_MISALIGNED_FETCH);
    TT_CHECK_EQ(m.cpu.mtval, TT_RAM_BASE + 0x402u);
    TT_CHECK_EQ(m.cpu.x[A2], 0xDEADBEEFu);
    tt_machine_free(&m);
}

/* ---- Illegal encodings ------------------------------------------------------- */

static void test_illegal_encodings(void)
{
    const uint32_t bad[] = {
        0x00000000u,                       /* all zeros: defined illegal */
        0xFFFFFFFFu,                       /* all ones */
        rv_r(0x02, A2, A1, 0, A0, OP_OP),  /* OP with unknown funct7 */
        rv_r(0x20, A2, A1, 1, A0, OP_OP),  /* "sub"-style sll */
        rv_b(8, A2, A1, 2),                /* branch funct3 = 2 */
        rv_i(0, A1, 3, A0, OP_LOAD),       /* load funct3 = 3 (ld, RV64) */
        rv_s(0, A2, A1, 3, OP_STORE),      /* store funct3 = 3 (sd, RV64) */
        rv_i(0, A1, 1, A0, OP_JALR),       /* jalr funct3 != 0 */
        rv_i(0, A1, 2, A0, OP_MISC_MEM),   /* fence funct3 = 2 */
        rv_i(0, A1, 4, A0, OP_SYSTEM),     /* SYSTEM funct3 = 4 */
        0x10200073u,                       /* sret: no S-mode here */
        0x12000073u,                       /* sfence.vma */
        0x0000007Bu                        /* custom-3 opcode */
    };
    size_t i;

    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        tt_machine_t m;

        tt_machine_init(&m);
        tt_machine_exec(&m, bad[i]);
        TT_CHECK_EQ(m.cpu.mcause, CAUSE_ILLEGAL_INSN);
        TT_CHECK_EQ(m.cpu.mtval, bad[i]);
        TT_CHECK_EQ(m.cpu.minstret, 0); /* a trapping insn does not retire */
        tt_machine_free(&m);
    }
}

static void test_fence_is_a_nop(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_exec(&m, 0x0FF0000Fu); /* fence iorw, iorw */
    tt_machine_exec(&m, 0x0000100Fu); /* fence.i */
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 8u);
    TT_CHECK_EQ(m.cpu.minstret, 2);
    tt_machine_free(&m);
}

void tt_test_suite_exec(void)
{
    tt_test_suite("Decode and execute (RV32IM)");
    TT_RUN_TEST(test_encoder_matches_llvm_mc);
    TT_RUN_TEST(test_decode_immediates);
    TT_RUN_TEST(test_alu_arithmetic_and_logic);
    TT_RUN_TEST(test_shifts);
    TT_RUN_TEST(test_shift_immediate_bit5_is_illegal);
    TT_RUN_TEST(test_x0_is_hardwired_zero);
    TT_RUN_TEST(test_lui_auipc);
    TT_RUN_TEST(test_m_multiply);
    TT_RUN_TEST(test_m_divide_rules);
    TT_RUN_TEST(test_load_sign_extension);
    TT_RUN_TEST(test_partial_stores);
    TT_RUN_TEST(test_misaligned_access_traps);
    TT_RUN_TEST(test_unmapped_access_faults);
    TT_RUN_TEST(test_branches);
    TT_RUN_TEST(test_misaligned_branch_target);
    TT_RUN_TEST(test_jal_jalr);
    TT_RUN_TEST(test_illegal_encodings);
    TT_RUN_TEST(test_fence_is_a_nop);
}
