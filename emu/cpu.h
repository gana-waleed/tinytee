/*
 * cpu.h - one RV32IM_Zicsr hart with Machine and User modes.
 */
#ifndef TT_CPU_H
#define TT_CPU_H

#include <stdbool.h>
#include <stdint.h>

#include "bus.h"
#include "pmp.h"
#include "riscv.h"

typedef struct {
    /* ---- Unprivileged state ---- */
    uint32_t x[32];      /* x0..x31; x[0] is never written, so reads 0 */
    uint32_t pc;

    /* ---- Privileged state ---- */
    tt_priv_t priv;      /* current privilege mode */
    uint32_t mstatus;    /* MIE, MPIE, MPP, TW */
    uint32_t mtvec;      /* trap handler address (direct mode only) */
    uint32_t mepc;       /* pc of the instruction that trapped */
    uint32_t mcause;     /* why we trapped */
    uint32_t mtval;      /* extra info: faulting address or instruction */
    uint32_t mscratch;   /* free for M-mode software (our monitor's sp) */
    uint32_t mie;        /* which interrupts are enabled */
    uint32_t mcounteren; /* which counters U-mode may read */
    uint32_t mcountinhibit; /* stop mcycle (bit 0) / minstret (bit 2) */
    uint64_t mcycle;     /* clock cycles (here: one per step) */
    uint64_t minstret;   /* instructions retired */
    tt_pmp_t pmp;

    tt_bus_t *bus;

    /* ---- Emulator bookkeeping (not architectural) ---- */
    uint32_t next_pc;      /* pc + 4 unless a jump/branch changes it */
    uint32_t exc_cause;    /* exception raised by the current instruction */
    uint32_t exc_tval;
    bool cycle_written;    /* this step wrote mcycle(h) / minstret(h) */
    bool instret_written;  /*   with a CSR instruction: the written value
                              replaces this step's increment */
    bool trace;            /* print every instruction (--trace) */
} tt_cpu_t;

/* Reset the hart: M-mode, pc = entry, all registers and CSRs zero. */
void tt_cpu_reset(tt_cpu_t *cpu, tt_bus_t *bus, uint32_t entry);

/* Execute one instruction, or take one trap. */
void tt_cpu_step(tt_cpu_t *cpu);

/* Step until the program ends (finisher / tohost) or max_steps is reached
 * (0 = no limit). Returns the number of steps taken. */
uint64_t tt_cpu_run(tt_cpu_t *cpu, uint64_t max_steps);

/* Record a synchronous exception for the current instruction. Always
 * returns false so an instruction can write `return tt_cpu_raise(...)`. */
bool tt_cpu_raise(tt_cpu_t *cpu, uint32_t cause, uint32_t tval);

/* Human-readable name of an mcause value ("load access fault", ...). */
const char *tt_cause_name(uint32_t cause);

#endif /* TT_CPU_H */
