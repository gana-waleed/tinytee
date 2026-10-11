/*
 * test_csr_trap.c - CSR access rules, trap entry/return, counters, timer.
 */
#include "harness.h"
#include "rvasm.h"

/* Execute one CSR instruction and return the trap cause (0 = none:
 * the tests clear mcause first and nothing here raises cause 0). */
static uint32_t exec_cause(tt_machine_t *m, uint32_t insn)
{
    m->cpu.mcause = 0;
    tt_machine_exec(m, insn);
    return m->cpu.mcause;
}

static void test_csr_read_modify_write(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    m.cpu.x[A1] = 0xF0F0;
    tt_machine_exec(&m, rv_csr("csrrw", A0, CSR_MSCRATCH, A1));
    TT_CHECK_EQ(m.cpu.x[A0], 0);           /* old value */
    TT_CHECK_EQ(m.cpu.mscratch, 0xF0F0);
    m.cpu.x[A1] = 0x000F;
    tt_machine_exec(&m, rv_csr("csrrs", A0, CSR_MSCRATCH, A1));
    TT_CHECK_EQ(m.cpu.x[A0], 0xF0F0);
    TT_CHECK_EQ(m.cpu.mscratch, 0xF0FF);
    m.cpu.x[A1] = 0x00F0;
    tt_machine_exec(&m, rv_csr("csrrc", A0, CSR_MSCRATCH, A1));
    TT_CHECK_EQ(m.cpu.mscratch, 0xF00F);
    tt_machine_exec(&m, rv_csr("csrrwi", A0, CSR_MSCRATCH, 31));
    TT_CHECK_EQ(m.cpu.x[A0], 0xF00F);
    TT_CHECK_EQ(m.cpu.mscratch, 31);
    tt_machine_exec(&m, rv_csr("csrrci", A0, CSR_MSCRATCH, 1));
    TT_CHECK_EQ(m.cpu.mscratch, 30);
    tt_machine_free(&m);
}

static void test_user_mode_cannot_touch_machine_csrs(void)
{
    const uint32_t csrs[] = {
        CSR_MSTATUS, CSR_MTVEC, CSR_MEPC, CSR_MSCRATCH, CSR_PMPCFG0,
        CSR_PMPADDR0, CSR_MCYCLE, CSR_MHARTID
    };
    size_t i;

    for (i = 0; i < sizeof csrs / sizeof csrs[0]; i++) {
        tt_machine_t m;
        uint32_t insn = rv_csr("csrrs", A0, csrs[i], ZERO); /* = csrr */

        tt_machine_init(&m);
        tt_machine_enter_user(&m);
        m.cpu.x[A0] = 0x1111;
        TT_CHECK_EQ(exec_cause(&m, insn), CAUSE_ILLEGAL_INSN);
        TT_CHECK_EQ(m.cpu.mtval, insn);
        TT_CHECK_EQ(m.cpu.x[A0], 0x1111); /* nothing was read */
        TT_CHECK(m.cpu.priv == PRIV_M);   /* now in the trap handler */
        tt_machine_free(&m);
    }
}

static void test_user_mode_cannot_reprogram_pmp(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    m.cpu.x[A1] = 0x1F; /* NAPOT RWX: "give me everything" */
    tt_machine_enter_user(&m);
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrw", ZERO, CSR_PMPCFG0, A1)),
                CAUSE_ILLEGAL_INSN);
    TT_CHECK_EQ(m.cpu.pmp.cfg[0], 0);
    tt_machine_free(&m);
}

static void test_read_only_and_missing_csrs(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    /* mhartid is read-only (address bits 11:10 = 0b11): writes trap even
     * in M-mode... */
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrw", ZERO, CSR_MHARTID, A1)),
                CAUSE_ILLEGAL_INSN);
    /* ...but csrrs with rs1 = x0 does not write, so it is a legal read. */
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrs", A0, CSR_MHARTID, ZERO)), 0);
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrs", A0, CSR_CYCLE, ZERO)), 0);
    /* csrrw ALWAYS writes, even from x0. */
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrw", A0, CSR_CYCLE, ZERO)),
                CAUSE_ILLEGAL_INSN);
    /* Unimplemented CSRs: satp (no MMU), a custom CSR, medeleg (no S). */
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrs", A0, 0x180, ZERO)),
                CAUSE_ILLEGAL_INSN);
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrs", A0, 0x7C0, ZERO)),
                CAUSE_ILLEGAL_INSN);
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrs", A0, 0x302, ZERO)),
                CAUSE_ILLEGAL_INSN);
    tt_machine_free(&m);
}

static void test_counter_access_needs_mcounteren(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_enter_user(&m);
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrs", A0, CSR_CYCLE, ZERO)),
                CAUSE_ILLEGAL_INSN);

    m.cpu.pc = TT_RAM_BASE;
    tt_machine_enter_user(&m);
    m.cpu.mcounteren = 1; /* CY only */
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrs", A0, CSR_CYCLE, ZERO)), 0);
    TT_CHECK_EQ(exec_cause(&m, rv_csr("csrrs", A0, CSR_INSTRET, ZERO)),
                CAUSE_ILLEGAL_INSN);
    tt_machine_free(&m);
}

static void test_warl_fields(void)
{
    tt_machine_t m;
    uint32_t misa = 0;

    tt_machine_init(&m);
    /* MPP = 1 (S-mode) does not exist here: legalised to U. */
    m.cpu.x[A1] = 1u << MSTATUS_MPP_SHIFT;
    tt_machine_exec(&m, rv_csr("csrrw", ZERO, CSR_MSTATUS, A1));
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MPP, 0);
    m.cpu.x[A1] = 0xFFFFFFFFu;
    tt_machine_exec(&m, rv_csr("csrrw", ZERO, CSR_MSTATUS, A1));
    TT_CHECK_EQ(m.cpu.mstatus, MSTATUS_MIE | MSTATUS_MPIE | MSTATUS_MPP |
                               MSTATUS_TW);
    /* mtvec: direct mode only; mepc: 4-byte aligned. */
    m.cpu.x[A1] = 0x80000403u;
    tt_machine_exec(&m, rv_csr("csrrw", ZERO, CSR_MTVEC, A1));
    TT_CHECK_EQ(m.cpu.mtvec, 0x80000400u);
    tt_machine_exec(&m, rv_csr("csrrw", ZERO, CSR_MEPC, A1));
    TT_CHECK_EQ(m.cpu.mepc, 0x80000400u);
    /* misa: RV32 with I, M, U; writes ignored. */
    tt_machine_exec(&m, rv_csr("csrrw", ZERO, CSR_MISA, ZERO));
    tt_machine_exec(&m, rv_csr("csrrs", A0, CSR_MISA, ZERO));
    misa = m.cpu.x[A0];
    TT_CHECK_EQ(misa >> 30, 1);
    TT_CHECK(misa & (1u << ('I' - 'A')));
    TT_CHECK(misa & (1u << ('M' - 'A')));
    TT_CHECK(misa & (1u << ('U' - 'A')));
    TT_CHECK(!(misa & (1u << ('S' - 'A'))));
    tt_machine_free(&m);
}

static void test_trap_entry_from_user(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_enter_user(&m);
    m.cpu.mstatus = MSTATUS_MIE;
    m.cpu.pc = TT_RAM_BASE + 0x40u;
    tt_machine_exec(&m, RV_ECALL);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_ECALL_U);
    TT_CHECK_EQ(m.cpu.mepc, TT_RAM_BASE + 0x40u); /* the ecall itself */
    TT_CHECK_EQ(m.cpu.pc, TT_TEST_MTVEC);
    TT_CHECK(m.cpu.priv == PRIV_M);
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MPP, 0);          /* came from U */
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MPIE, MSTATUS_MPIE); /* old MIE */
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MIE, 0);          /* masked */
    tt_machine_free(&m);
}

static void test_trap_entry_from_machine(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_exec(&m, RV_ECALL);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_ECALL_M);
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MPP, MSTATUS_MPP); /* came from M */
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MPIE, 0);
    m.cpu.pc = TT_RAM_BASE;
    tt_machine_exec(&m, RV_EBREAK);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_BREAKPOINT);
    TT_CHECK_EQ(m.cpu.mtval, TT_RAM_BASE);
    tt_machine_free(&m);
}

static void test_mret(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_allow_user(&m); /* so U-mode can fetch after the mret */
    m.cpu.mepc = TT_RAM_BASE + 0x100u;
    m.cpu.mstatus = MSTATUS_MPIE; /* MPP = U, MIE = 0 */
    tt_machine_exec(&m, RV_MRET);
    TT_CHECK(m.cpu.priv == PRIV_U);
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 0x100u);
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MIE, MSTATUS_MIE);   /* <- MPIE */
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MPIE, MSTATUS_MPIE); /* set to 1 */
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MPP, 0);

    /* mret from U-mode is illegal: it would be a privilege escalation. */
    TT_CHECK_EQ(exec_cause(&m, RV_MRET), CAUSE_ILLEGAL_INSN);
    TT_CHECK_EQ(m.cpu.mepc, TT_RAM_BASE + 0x100u);
    tt_machine_free(&m);
}

static void test_precise_fault_has_no_side_effects(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    m.cpu.x[A0] = 0x77;
    m.cpu.x[A1] = 0x30000000u; /* unmapped */
    tt_machine_exec(&m, rv_load("lw", A0, A1, 0));
    TT_CHECK_EQ(m.cpu.x[A0], 0x77);
    TT_CHECK_EQ(m.cpu.minstret, 0);
    TT_CHECK_EQ(m.cpu.mcycle, 1); /* a cycle was spent, nothing retired */
    tt_machine_free(&m);
}

static void test_counters(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    tt_machine_exec(&m, RV_NOP);
    tt_machine_exec(&m, RV_NOP);
    TT_CHECK_EQ(m.cpu.minstret, 2);
    TT_CHECK_EQ(m.cpu.mcycle, 2);
    /* csrr minstret reads the count BEFORE its own retirement. */
    tt_machine_exec(&m, rv_csr("csrrs", A0, CSR_MINSTRET, ZERO));
    TT_CHECK_EQ(m.cpu.x[A0], 2);
    /* A write replaces this instruction's increment. */
    tt_machine_exec(&m, rv_csr("csrrwi", ZERO, CSR_MINSTRET, 0));
    tt_machine_exec(&m, rv_csr("csrrs", A0, CSR_MINSTRET, ZERO));
    TT_CHECK_EQ(m.cpu.x[A0], 0);
    /* 64-bit carry into minstreth. */
    m.cpu.minstret = 0xFFFFFFFFu;
    tt_machine_exec(&m, RV_NOP);
    tt_machine_exec(&m, rv_csr("csrrs", A0, CSR_MINSTRETH, ZERO));
    TT_CHECK_EQ(m.cpu.x[A0], 1);
    /* Writing mcycle replaces mcycle's increment but not minstret's. */
    m.cpu.minstret = 5;
    tt_machine_exec(&m, rv_csr("csrrwi", ZERO, CSR_MCYCLE, 0));
    TT_CHECK_EQ(m.cpu.mcycle, 0);
    TT_CHECK_EQ(m.cpu.minstret, 6);
    /* mcountinhibit.IR stops minstret. */
    m.cpu.mcountinhibit = 4;
    m.cpu.minstret = 10;
    tt_machine_exec(&m, RV_NOP);
    TT_CHECK_EQ(m.cpu.minstret, 10);
    tt_machine_free(&m);
}

static void arm_timer(tt_machine_t *m, uint64_t when)
{
    m->bus.mtime = 0;
    m->bus.mtimecmp = when;
    m->cpu.mie = MIP_MTIP;
}

static void test_timer_interrupt(void)
{
    tt_machine_t m;

    /* M-mode with MIE = 0: pending but not taken. */
    tt_machine_init(&m);
    arm_timer(&m, 1);
    tt_machine_exec(&m, RV_NOP);
    tt_machine_exec(&m, RV_NOP);
    TT_CHECK_EQ(m.cpu.mcause, 0);
    TT_CHECK_EQ(m.cpu.pc, TT_RAM_BASE + 8u);
    /* Reading mip shows it pending. */
    tt_machine_exec(&m, rv_csr("csrrs", A0, CSR_MIP, ZERO));
    TT_CHECK_EQ(m.cpu.x[A0], MIP_MTIP);
    /* Setting MIE lets it in before the next instruction. */
    m.cpu.mstatus = MSTATUS_MIE;
    tt_machine_exec(&m, RV_NOP);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_INTERRUPT_FLAG | IRQ_M_TIMER);
    TT_CHECK_EQ(m.cpu.mepc, TT_RAM_BASE + 12u); /* not executed yet */
    TT_CHECK_EQ(m.cpu.pc, TT_TEST_MTVEC);
    tt_machine_free(&m);

    /* U-mode: M-level interrupts are taken even with MIE = 0. */
    tt_machine_init(&m);
    arm_timer(&m, 1);
    tt_machine_enter_user(&m);
    tt_machine_exec(&m, RV_NOP);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_INTERRUPT_FLAG | IRQ_M_TIMER);
    TT_CHECK(m.cpu.priv == PRIV_M);
    TT_CHECK_EQ(m.cpu.mstatus & MSTATUS_MPP, 0);
    tt_machine_free(&m);
}

static void test_wfi(void)
{
    tt_machine_t m;

    /* wfi fast-forwards an armed timer instead of spinning. */
    tt_machine_init(&m);
    arm_timer(&m, 5000);
    tt_machine_exec(&m, RV_WFI);
    TT_CHECK(m.bus.mtime >= 5000);
    tt_machine_free(&m);

    /* mstatus.TW = 1 forbids wfi in U-mode. */
    tt_machine_init(&m);
    m.cpu.mstatus = MSTATUS_TW;
    tt_machine_enter_user(&m);
    TT_CHECK_EQ(exec_cause(&m, RV_WFI), CAUSE_ILLEGAL_INSN);
    tt_machine_free(&m);
}

static void test_fetch_outside_ram_faults(void)
{
    tt_machine_t m;

    tt_machine_init(&m);
    m.cpu.pc = TT_UART_BASE; /* never execute device registers */
    tt_cpu_step(&m.cpu);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_FETCH_ACCESS_FAULT);
    TT_CHECK_EQ(m.cpu.mtval, TT_UART_BASE);
    TT_CHECK_EQ(m.cpu.mepc, TT_UART_BASE);
    tt_machine_free(&m);
}

void tt_test_suite_csr_trap(void)
{
    tt_test_suite("CSRs, traps, counters and the timer");
    TT_RUN_TEST(test_csr_read_modify_write);
    TT_RUN_TEST(test_user_mode_cannot_touch_machine_csrs);
    TT_RUN_TEST(test_user_mode_cannot_reprogram_pmp);
    TT_RUN_TEST(test_read_only_and_missing_csrs);
    TT_RUN_TEST(test_counter_access_needs_mcounteren);
    TT_RUN_TEST(test_warl_fields);
    TT_RUN_TEST(test_trap_entry_from_user);
    TT_RUN_TEST(test_trap_entry_from_machine);
    TT_RUN_TEST(test_mret);
    TT_RUN_TEST(test_precise_fault_has_no_side_effects);
    TT_RUN_TEST(test_counters);
    TT_RUN_TEST(test_timer_interrupt);
    TT_RUN_TEST(test_wfi);
    TT_RUN_TEST(test_fetch_outside_ram_faults);
}
