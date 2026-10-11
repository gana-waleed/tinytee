/*
 * riscv_csr.h - CSR access and PMP encodings for the RV32 firmware.
 *
 * CSR numbers must be known at assembly time (they are encoded in the
 * instruction), so these are macros that paste the CSR name into the
 * instruction text: CSR_WRITE(mtvec, x) becomes "csrw mtvec, <reg>".
 */
#ifndef TT_RISCV_CSR_H
#define TT_RISCV_CSR_H

#include <stdint.h>

#define CSR_READ(csr, var) \
    __asm__ volatile("csrr %0, " #csr : "=r"(var))
#define CSR_WRITE(csr, value) \
    __asm__ volatile("csrw " #csr ", %0" : : "r"((uint32_t)(value)))
#define CSR_SET(csr, bits) \
    __asm__ volatile("csrs " #csr ", %0" : : "r"((uint32_t)(bits)))

/* mcause values the monitor cares about (privileged spec, table 3.6). */
#define MCAUSE_INTERRUPT        0x80000000u
#define MCAUSE_M_TIMER_IRQ      (MCAUSE_INTERRUPT | 7u)
#define MCAUSE_MISALIGNED_FETCH 0u
#define MCAUSE_FETCH_FAULT      1u
#define MCAUSE_ILLEGAL_INSN     2u
#define MCAUSE_BREAKPOINT       3u
#define MCAUSE_MISALIGNED_LOAD  4u
#define MCAUSE_LOAD_FAULT       5u
#define MCAUSE_MISALIGNED_STORE 6u
#define MCAUSE_STORE_FAULT      7u
#define MCAUSE_ECALL_U          8u

#define MIE_MTIE (1u << 7)

/* PMP configuration byte: | L | 0 0 | A A | X | W | R | */
#define PMP_R      0x01u
#define PMP_W      0x02u
#define PMP_X      0x04u
#define PMP_OFF    0x00u
#define PMP_TOR    0x08u /* A = 1 */
#define PMP_NA4    0x10u /* A = 2 */
#define PMP_NAPOT  0x18u /* A = 3 */
#define PMP_A_MASK 0x18u
#define PMP_L      0x80u

#endif /* TT_RISCV_CSR_H */
