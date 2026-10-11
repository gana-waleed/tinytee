/*
 * cpu.c - fetch, decode, execute, trap. The heart of the emulator.
 *
 * One call to tt_cpu_step() does what a simple in-order core does per
 * instruction:
 *
 *   1. take a pending, enabled interrupt instead of executing (if any)
 *   2. fetch the 32-bit word at pc            (PMP execute check)
 *   3. decode it by its opcode and execute    (PMP read/write checks)
 *   4. retire: commit pc, count the instruction
 *      ...or, if step 2 or 3 raised an exception, enter the trap handler
 *
 * Exceptions are PRECISE: an instruction that faults changes no register
 * and no memory, so the handler sees the machine exactly as it was before
 * the instruction and mepc points at the instruction itself. Every
 * executor below therefore checks everything that can fail BEFORE it
 * writes its destination register.
 */
#include "cpu.h"

#include <stdio.h>

#include "csr.h"
#include "decode.h"
#include "disasm.h"

/* ---- Small helpers --------------------------------------------------- */

/* x0 is hard-wired to zero: writes to it are simply dropped. */
static void tt_set_reg(tt_cpu_t *cpu, uint32_t rd, uint32_t value)
{
    if (rd != 0) {
        cpu->x[rd] = value;
    }
}

/* A register viewed as a signed two's complement number. Done with
 * arithmetic because converting an out-of-range unsigned value to a signed
 * type is implementation-defined in C99. */
static int64_t tt_signed(uint32_t v)
{
    return (v & 0x80000000u) ? (int64_t)v - 0x100000000LL : (int64_t)v;
}

/* Arithmetic right shift (copies the sign bit in from the left).
 * For a negative v, ~v is non-negative, so shifting it logically and
 * inverting back gives the sign-filled result - again avoiding the
 * implementation-defined ">>" on negative signed integers. */
static uint32_t tt_sra(uint32_t v, unsigned shamt)
{
    return (v & 0x80000000u) ? ~(~v >> shamt) : v >> shamt;
}

bool tt_cpu_raise(tt_cpu_t *cpu, uint32_t cause, uint32_t tval)
{
    cpu->exc_cause = cause;
    cpu->exc_tval = tval;
    return false;
}

/* The spec lets mtval hold the faulting instruction word for illegal
 * instructions; it is far more useful to a handler than 0. */
static bool tt_illegal(tt_cpu_t *cpu, uint32_t insn)
{
    return tt_cpu_raise(cpu, CAUSE_ILLEGAL_INSN, insn);
}

const char *tt_cause_name(uint32_t cause)
{
    if (cause & CAUSE_INTERRUPT_FLAG) {
        switch (cause & ~CAUSE_INTERRUPT_FLAG) {
        case IRQ_M_SOFT:  return "machine software interrupt";
        case IRQ_M_TIMER: return "machine timer interrupt";
        case IRQ_M_EXT:   return "machine external interrupt";
        default:          return "unknown interrupt";
        }
    }
    switch (cause) {
    case CAUSE_MISALIGNED_FETCH:   return "instruction address misaligned";
    case CAUSE_FETCH_ACCESS_FAULT: return "instruction access fault";
    case CAUSE_ILLEGAL_INSN:       return "illegal instruction";
    case CAUSE_BREAKPOINT:         return "breakpoint";
    case CAUSE_MISALIGNED_LOAD:    return "load address misaligned";
    case CAUSE_LOAD_ACCESS_FAULT:  return "load access fault";
    case CAUSE_MISALIGNED_STORE:   return "store address misaligned";
    case CAUSE_STORE_ACCESS_FAULT: return "store access fault";
    case CAUSE_ECALL_U:            return "environment call from U-mode";
    case CAUSE_ECALL_M:            return "environment call from M-mode";
    default:                       return "unknown exception";
    }
}

static char tt_priv_letter(tt_priv_t priv)
{
    return priv == PRIV_M ? 'M' : 'U';
}

/* ---- Memory access: alignment, then PMP, then the bus ---------------- */

static bool tt_cpu_load(tt_cpu_t *cpu, uint32_t addr, unsigned size,
                        uint32_t *value)
{
    if (addr & (size - 1u)) {
        return tt_cpu_raise(cpu, CAUSE_MISALIGNED_LOAD, addr);
    }
    if (!tt_pmp_check(&cpu->pmp, addr, size, PMP_R, cpu->priv) ||
        !tt_bus_load(cpu->bus, addr, size, value)) {
        return tt_cpu_raise(cpu, CAUSE_LOAD_ACCESS_FAULT, addr);
    }
    return true;
}

static bool tt_cpu_store(tt_cpu_t *cpu, uint32_t addr, unsigned size,
                         uint32_t value)
{
    if (addr & (size - 1u)) {
        return tt_cpu_raise(cpu, CAUSE_MISALIGNED_STORE, addr);
    }
    if (!tt_pmp_check(&cpu->pmp, addr, size, PMP_W, cpu->priv) ||
        !tt_bus_store(cpu->bus, addr, size, value)) {
        return tt_cpu_raise(cpu, CAUSE_STORE_ACCESS_FAULT, addr);
    }
    return true;
}

/* Instructions may only be fetched from RAM (never from a device), and
 * only where PMP grants execute permission. pc is always 4-byte aligned:
 * misaligned targets are caught by the jump that produced them. */
static bool tt_cpu_fetch(tt_cpu_t *cpu, uint32_t *insn)
{
    if (!tt_bus_in_ram(cpu->bus, cpu->pc, 4) ||
        !tt_pmp_check(&cpu->pmp, cpu->pc, 4, PMP_X, cpu->priv)) {
        return tt_cpu_raise(cpu, CAUSE_FETCH_ACCESS_FAULT, cpu->pc);
    }
    *insn = tt_bus_ram_read32(cpu->bus, cpu->pc);
    return true;
}

/* ---- Control transfer ------------------------------------------------ */

/* Without the C extension every instruction is 4-byte aligned. A jump or
 * TAKEN branch to any other address raises "instruction address
 * misaligned" on the jump itself (mepc = the jump, mtval = the target). */
static bool tt_jump(tt_cpu_t *cpu, uint32_t target)
{
    if (target & 3u) {
        return tt_cpu_raise(cpu, CAUSE_MISALIGNED_FETCH, target);
    }
    cpu->next_pc = target;
    return true;
}

static bool tt_exec_jal(tt_cpu_t *cpu, uint32_t insn)
{
    if (!tt_jump(cpu, cpu->pc + tt_imm_j(insn))) {
        return false; /* precise: rd not written */
    }
    tt_set_reg(cpu, tt_rd(insn), cpu->pc + 4u);
    return true;
}

static bool tt_exec_jalr(tt_cpu_t *cpu, uint32_t insn)
{
    /* Compute the target before writing rd: rd may be the same as rs1.
     * The spec clears bit 0 of the sum (it is "ignored"). */
    uint32_t target = (cpu->x[tt_rs1(insn)] + tt_imm_i(insn)) & ~1u;

    if (tt_funct3(insn) != 0) {
        return tt_illegal(cpu, insn);
    }
    if (!tt_jump(cpu, target)) {
        return false;
    }
    tt_set_reg(cpu, tt_rd(insn), cpu->pc + 4u);
    return true;
}

static bool tt_exec_branch(tt_cpu_t *cpu, uint32_t insn)
{
    uint32_t a = cpu->x[tt_rs1(insn)];
    uint32_t b = cpu->x[tt_rs2(insn)];
    bool taken;

    switch (tt_funct3(insn)) {
    case 0: taken = (a == b); break;                         /* beq  */
    case 1: taken = (a != b); break;                         /* bne  */
    case 4: taken = (tt_signed(a) < tt_signed(b)); break;    /* blt  */
    case 5: taken = (tt_signed(a) >= tt_signed(b)); break;   /* bge  */
    case 6: taken = (a < b); break;                          /* bltu */
    case 7: taken = (a >= b); break;                         /* bgeu */
    default: return tt_illegal(cpu, insn);
    }
    if (!taken) {
        return true; /* a not-taken branch never faults, even if the
                        target would have been misaligned */
    }
    return tt_jump(cpu, cpu->pc + tt_imm_b(insn));
}

/* ---- Loads and stores ------------------------------------------------- */

static bool tt_exec_load(tt_cpu_t *cpu, uint32_t insn)
{
    uint32_t addr = cpu->x[tt_rs1(insn)] + tt_imm_i(insn);
    uint32_t value;
    unsigned size;
    bool sign_extend;

    switch (tt_funct3(insn)) {
    case 0: size = 1; sign_extend = true;  break; /* lb  */
    case 1: size = 2; sign_extend = true;  break; /* lh  */
    case 2: size = 4; sign_extend = false; break; /* lw  */
    case 4: size = 1; sign_extend = false; break; /* lbu */
    case 5: size = 2; sign_extend = false; break; /* lhu */
    default: return tt_illegal(cpu, insn);
    }
    if (!tt_cpu_load(cpu, addr, size, &value)) {
        return false;
    }
    if (sign_extend) {
        value = tt_sext(value, 8u * size);
    }
    tt_set_reg(cpu, tt_rd(insn), value);
    return true;
}

static bool tt_exec_store(tt_cpu_t *cpu, uint32_t insn)
{
    uint32_t addr = cpu->x[tt_rs1(insn)] + tt_imm_s(insn);
    uint32_t funct3 = tt_funct3(insn);

    if (funct3 > 2) {
        return tt_illegal(cpu, insn);
    }
    /* sb, sh, sw store the low 1, 2 or 4 bytes of rs2. */
    return tt_cpu_store(cpu, addr, 1u << funct3, cpu->x[tt_rs2(insn)]);
}

/* ---- Integer computation ---------------------------------------------- */

static bool tt_exec_op_imm(tt_cpu_t *cpu, uint32_t insn)
{
    uint32_t a = cpu->x[tt_rs1(insn)];
    uint32_t imm = tt_imm_i(insn);
    uint32_t shamt = tt_rs2(insn); /* shift amount sits where rs2 would */
    uint32_t funct7 = tt_funct7(insn);
    uint32_t result;

    switch (tt_funct3(insn)) {
    case 0: result = a + imm; break;                              /* addi  */
    case 2: result = tt_signed(a) < tt_signed(imm); break;        /* slti  */
    case 3: result = a < imm; break; /* sltiu: imm is sign-extended, then
                                        compared as unsigned */
    case 4: result = a ^ imm; break;                              /* xori  */
    case 6: result = a | imm; break;                              /* ori   */
    case 7: result = a & imm; break;                              /* andi  */
    case 1:                                                       /* slli  */
        /* On RV32 a shift amount needs 5 bits; an encoding with bit 25
         * (shamt[5]) or any other funct7 bit set is illegal. */
        if (funct7 != 0x00) {
            return tt_illegal(cpu, insn);
        }
        result = a << shamt;
        break;
    case 5:
        if (funct7 == 0x00) {
            result = a >> shamt;                                  /* srli  */
        } else if (funct7 == 0x20) {
            result = tt_sra(a, shamt);                            /* srai  */
        } else {
            return tt_illegal(cpu, insn);
        }
        break;
    default: /* unreachable: funct3 has 3 bits and all 8 are handled */
        return tt_illegal(cpu, insn);
    }
    tt_set_reg(cpu, tt_rd(insn), result);
    return true;
}

/* M extension. The spec defines every corner case instead of trapping:
 *  - division by zero: quotient = all ones (-1 / 2^32-1), remainder = a
 *  - signed overflow (-2^31 / -1): quotient = -2^31, remainder = 0
 * so no instruction in RV32IM can raise an arithmetic exception. */
static uint32_t tt_muldiv(uint32_t funct3, uint32_t a, uint32_t b)
{
    const uint32_t int_min = 0x80000000u;
    const uint32_t minus_one = 0xFFFFFFFFu;

    switch (funct3) {
    case 0: /* mul: the low 32 bits are the same signed or unsigned */
        return (uint32_t)((uint64_t)a * b);
    case 1: /* mulh: high 32 bits of signed x signed */
        return (uint32_t)((uint64_t)(tt_signed(a) * tt_signed(b)) >> 32);
    case 2: /* mulhsu: signed x unsigned; |product| < 2^63, fits int64 */
        return (uint32_t)((uint64_t)(tt_signed(a) * (int64_t)b) >> 32);
    case 3: /* mulhu: unsigned x unsigned */
        return (uint32_t)(((uint64_t)a * b) >> 32);
    case 4: /* div (C99 also truncates toward zero, like RISC-V) */
        if (b == 0) {
            return minus_one;
        }
        if (a == int_min && b == minus_one) {
            return int_min;
        }
        return (uint32_t)(tt_signed(a) / tt_signed(b));
    case 5: /* divu */
        return (b == 0) ? minus_one : a / b;
    case 6: /* rem (sign follows the dividend, in C99 and RISC-V) */
        if (b == 0) {
            return a;
        }
        if (a == int_min && b == minus_one) {
            return 0;
        }
        return (uint32_t)(tt_signed(a) % tt_signed(b));
    default: /* 7: remu */
        return (b == 0) ? a : a % b;
    }
}

static bool tt_exec_op(tt_cpu_t *cpu, uint32_t insn)
{
    uint32_t a = cpu->x[tt_rs1(insn)];
    uint32_t b = cpu->x[tt_rs2(insn)];
    uint32_t shamt = b & 0x1Fu; /* register shifts use only 5 bits */
    uint32_t funct3 = tt_funct3(insn);
    uint32_t funct7 = tt_funct7(insn);
    uint32_t result;

    if (funct7 == 0x01) {
        result = tt_muldiv(funct3, a, b);
    } else if (funct7 == 0x00) {
        switch (funct3) {
        case 0: result = a + b; break;                            /* add  */
        case 1: result = a << shamt; break;                       /* sll  */
        case 2: result = tt_signed(a) < tt_signed(b); break;      /* slt  */
        case 3: result = a < b; break;                            /* sltu */
        case 4: result = a ^ b; break;                            /* xor  */
        case 5: result = a >> shamt; break;                       /* srl  */
        case 6: result = a | b; break;                            /* or   */
        default: result = a & b; break;                           /* and  */
        }
    } else if (funct7 == 0x20 && funct3 == 0) {
        result = a - b;                                           /* sub  */
    } else if (funct7 == 0x20 && funct3 == 5) {
        result = tt_sra(a, shamt);                                /* sra  */
    } else {
        return tt_illegal(cpu, insn);
    }
    tt_set_reg(cpu, tt_rd(insn), result);
    return true;
}

static bool tt_exec_misc_mem(tt_cpu_t *cpu, uint32_t insn)
{
    /* fence orders memory accesses and fence.i (Zifencei) synchronises
     * instruction fetch with earlier stores. This hart executes strictly
     * one instruction at a time and has no caches, so both are no-ops. */
    if (tt_funct3(insn) > 1) {
        return tt_illegal(cpu, insn);
    }
    return true;
}

/* ---- Privileged instructions and CSRs --------------------------------- */

/* mret: return from a trap. Undo what trap entry did: restore the
 * privilege mode from MPP and the interrupt enable from MPIE, then jump
 * to mepc. MPP is set to the least-privileged mode (U) afterwards. */
static void tt_mret(tt_cpu_t *cpu)
{
    uint32_t mpp = (cpu->mstatus & MSTATUS_MPP) >> MSTATUS_MPP_SHIFT;
    uint32_t s = cpu->mstatus;

    s = (s & MSTATUS_MPIE) ? (s | MSTATUS_MIE) : (s & ~MSTATUS_MIE);
    s |= MSTATUS_MPIE;
    s &= ~MSTATUS_MPP;
    cpu->mstatus = s;
    cpu->priv = (mpp == PRIV_M) ? PRIV_M : PRIV_U;
    cpu->next_pc = cpu->mepc;
}

/* wfi: "wait for interrupt". Executing it as a no-op is legal. When the
 * timer interrupt is enabled and armed we fast-forward mtime to mtimecmp,
 * i.e. we skip the idle time instead of simulating it. */
static void tt_wfi(tt_cpu_t *cpu)
{
    tt_bus_t *bus = cpu->bus;

    if ((cpu->mie & MIP_MTIP) && bus->mtimecmp != UINT64_MAX &&
        bus->mtime < bus->mtimecmp) {
        bus->mtime = bus->mtimecmp;
    }
}

static bool tt_exec_system_insn(tt_cpu_t *cpu, uint32_t insn)
{
    switch (insn) {
    case INSN_ECALL:
        /* The cause tells the handler which mode asked for the service. */
        return tt_cpu_raise(cpu, cpu->priv == PRIV_U ? CAUSE_ECALL_U
                                                     : CAUSE_ECALL_M, 0);
    case INSN_EBREAK:
        return tt_cpu_raise(cpu, CAUSE_BREAKPOINT, cpu->pc);
    case INSN_MRET:
        if (cpu->priv != PRIV_M) {
            return tt_illegal(cpu, insn); /* U-mode cannot "return" to M */
        }
        tt_mret(cpu);
        return true;
    case INSN_WFI:
        /* mstatus.TW = 1 forbids WFI below M-mode (so an app cannot stall
         * the core while the monitor wants the timer). */
        if (cpu->priv == PRIV_U && (cpu->mstatus & MSTATUS_TW)) {
            return tt_illegal(cpu, insn);
        }
        tt_wfi(cpu);
        return true;
    default:
        return tt_illegal(cpu, insn); /* sret, sfence.vma, ... */
    }
}

/* csrrw / csrrs / csrrc and their immediate forms (Zicsr).
 *   csrrw: rd = csr; csr = src
 *   csrrs: rd = csr; csr |= src   (set bits)
 *   csrrc: rd = csr; csr &= ~src  (clear bits)
 * Two special cases matter for side effects and for read-only CSRs:
 *   - csrrw with rd = x0 does not read the CSR,
 *   - csrrs/csrrc with rs1 = x0 (or zimm = 0) do not write it, which is
 *     how "csrr rd, cycle" can read a read-only CSR legally. */
static bool tt_exec_csr(tt_cpu_t *cpu, uint32_t insn)
{
    uint32_t addr = tt_csr_addr(insn);
    uint32_t rd = tt_rd(insn);
    uint32_t rs1 = tt_rs1(insn);
    uint32_t funct3 = tt_funct3(insn);
    uint32_t op = funct3 & 3u;           /* 1 = rw, 2 = rs, 3 = rc */
    uint32_t src = (funct3 & 4u) ? rs1   /* immediate form: zimm[4:0] */
                                 : cpu->x[rs1];
    bool do_read = (op != 1u) || (rd != 0);
    bool do_write = (op == 1u) || (rs1 != 0);
    uint32_t old = 0;

    if (op == 0) {
        return tt_illegal(cpu, insn); /* funct3 = 4 is not a CSR op */
    }
    if (do_read && !tt_csr_read(cpu, addr, &old)) {
        return tt_illegal(cpu, insn);
    }
    if (do_write) {
        uint32_t value = (op == 1u) ? src
                       : (op == 2u) ? (old | src)
                                    : (old & ~src);
        if (!tt_csr_write(cpu, addr, value)) {
            return tt_illegal(cpu, insn);
        }
    }
    tt_set_reg(cpu, rd, old);
    return true;
}

static bool tt_exec_system(tt_cpu_t *cpu, uint32_t insn)
{
    if (tt_funct3(insn) == 0) {
        return tt_exec_system_insn(cpu, insn);
    }
    return tt_exec_csr(cpu, insn);
}

/* ---- Decode: dispatch on the major opcode ----------------------------- */

static bool tt_execute(tt_cpu_t *cpu, uint32_t insn)
{
    switch (tt_opcode(insn)) {
    case OP_LUI:
        tt_set_reg(cpu, tt_rd(insn), tt_imm_u(insn));
        return true;
    case OP_AUIPC:
        tt_set_reg(cpu, tt_rd(insn), cpu->pc + tt_imm_u(insn));
        return true;
    case OP_JAL:      return tt_exec_jal(cpu, insn);
    case OP_JALR:     return tt_exec_jalr(cpu, insn);
    case OP_BRANCH:   return tt_exec_branch(cpu, insn);
    case OP_LOAD:     return tt_exec_load(cpu, insn);
    case OP_STORE:    return tt_exec_store(cpu, insn);
    case OP_OP_IMM:   return tt_exec_op_imm(cpu, insn);
    case OP_OP:       return tt_exec_op(cpu, insn);
    case OP_MISC_MEM: return tt_exec_misc_mem(cpu, insn);
    case OP_SYSTEM:   return tt_exec_system(cpu, insn);
    default:          return tt_illegal(cpu, insn);
    }
}

/* ---- Traps -------------------------------------------------------------- */

/* Trap entry (privileged spec 3.1.6.1 and 3.3.1). In hardware this all
 * happens in a single cycle:
 *   mepc   <- pc of the faulting (or interrupted) instruction
 *   mcause <- the reason, mtval <- extra information
 *   MPIE   <- MIE, MIE <- 0     interrupts off inside the handler
 *   MPP    <- current mode      so mret knows where to return
 *   mode   <- M, pc <- mtvec    (direct mode: one entry point for all) */
static void tt_trap(tt_cpu_t *cpu, uint32_t cause, uint32_t tval)
{
    uint32_t s = cpu->mstatus;

    if (cpu->trace) {
        printf("[%c] trap: %s (mcause=0x%08lx, mtval=0x%08lx, "
               "mepc=0x%08lx) -> mtvec 0x%08lx\n",
               tt_priv_letter(cpu->priv), tt_cause_name(cause),
               (unsigned long)cause, (unsigned long)tval,
               (unsigned long)cpu->pc, (unsigned long)cpu->mtvec);
    }
    cpu->mepc = cpu->pc;
    cpu->mcause = cause;
    cpu->mtval = tval;
    s = (s & MSTATUS_MIE) ? (s | MSTATUS_MPIE) : (s & ~MSTATUS_MPIE);
    s &= ~MSTATUS_MIE;
    s = (s & ~MSTATUS_MPP) | ((uint32_t)cpu->priv << MSTATUS_MPP_SHIFT);
    cpu->mstatus = s;
    cpu->priv = PRIV_M;
    cpu->pc = cpu->mtvec;
}

/* The only interrupt source on this board is the CLINT timer (MTIP).
 * M-level interrupts are taken in U-mode regardless of mstatus.MIE, and
 * in M-mode only if MIE is set (privileged spec 3.1.6.1). */
static bool tt_take_interrupt(tt_cpu_t *cpu)
{
    bool pending = tt_bus_timer_pending(cpu->bus) && (cpu->mie & MIP_MTIP);
    bool enabled = cpu->priv == PRIV_U || (cpu->mstatus & MSTATUS_MIE);

    if (!pending || !enabled) {
        return false;
    }
    tt_trap(cpu, CAUSE_INTERRUPT_FLAG | IRQ_M_TIMER, 0);
    return true;
}

static void tt_trace_insn(const tt_cpu_t *cpu, uint32_t insn)
{
    char text[64];

    tt_disasm(insn, cpu->pc, text, sizeof text);
    printf("[%c] %08lx: %08lx  %s\n", tt_priv_letter(cpu->priv),
           (unsigned long)cpu->pc, (unsigned long)insn, text);
}

/* ---- Public interface ------------------------------------------------- */

void tt_cpu_reset(tt_cpu_t *cpu, tt_bus_t *bus, uint32_t entry)
{
    unsigned i;

    for (i = 0; i < 32; i++) {
        cpu->x[i] = 0;
    }
    cpu->pc = entry;
    cpu->priv = PRIV_M; /* every RISC-V hart resets into M-mode */
    cpu->mstatus = 0;
    cpu->mtvec = 0;
    cpu->mepc = 0;
    cpu->mcause = 0;
    cpu->mtval = 0;
    cpu->mscratch = 0;
    cpu->mie = 0;
    cpu->mcounteren = 0;
    cpu->mcountinhibit = 0;
    cpu->mcycle = 0;
    cpu->minstret = 0;
    tt_pmp_reset(&cpu->pmp);
    cpu->bus = bus;
    cpu->next_pc = entry;
    cpu->exc_cause = 0;
    cpu->exc_tval = 0;
    cpu->cycle_written = false;
    cpu->instret_written = false;
    cpu->trace = false;
}

/* Fetch, execute and retire one instruction, or trap if it faults. */
static void tt_execute_one(tt_cpu_t *cpu)
{
    uint32_t insn = 0;

    cpu->next_pc = cpu->pc + 4u;
    if (!tt_cpu_fetch(cpu, &insn)) {
        tt_trap(cpu, cpu->exc_cause, cpu->exc_tval);
        return;
    }
    if (cpu->trace) {
        tt_trace_insn(cpu, insn);
    }
    if (!tt_execute(cpu, insn)) {
        tt_trap(cpu, cpu->exc_cause, cpu->exc_tval);
        return; /* a trapping instruction does not retire */
    }
    cpu->pc = cpu->next_pc;
    /* A CSR write to minstret by this very instruction replaces its own
     * increment, so "csrw minstret, 0; csrr a0, minstret" reads 0. */
    if (!cpu->instret_written && !(cpu->mcountinhibit & 4u)) {
        cpu->minstret++;
    }
}

void tt_cpu_step(tt_cpu_t *cpu)
{
    tt_bus_tick(cpu->bus);
    cpu->cycle_written = false;
    cpu->instret_written = false;

    if (!tt_take_interrupt(cpu)) {
        tt_execute_one(cpu);
    }
    if (!cpu->cycle_written && !(cpu->mcountinhibit & 1u)) {
        cpu->mcycle++;
    }
}

uint64_t tt_cpu_run(tt_cpu_t *cpu, uint64_t max_steps)
{
    uint64_t steps = 0;

    while (!cpu->bus->halted && (max_steps == 0 || steps < max_steps)) {
        tt_cpu_step(cpu);
        steps++;
    }
    return steps;
}
