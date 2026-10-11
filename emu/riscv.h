/*
 * riscv.h - architectural constants from the RISC-V specifications.
 *
 * Everything here is a number defined by the ISA manuals (Volume I:
 * unprivileged, Volume II: privileged), collected in one place so the rest
 * of the emulator reads like the spec: CSR_MSTATUS instead of 0x300,
 * CAUSE_ECALL_U instead of 8.
 */
#ifndef TT_RISCV_H
#define TT_RISCV_H

/* ---- Privilege levels (privileged spec, section 1.2) ------------------
 * The encoding matters: it is what mstatus.MPP stores and what bits 9:8
 * of a CSR address are compared against. We implement M and U only. */
typedef enum {
    PRIV_U = 0, /* User: untrusted applications */
    PRIV_M = 3  /* Machine: the most privileged mode, our secure monitor */
} tt_priv_t;

/* ---- Major opcodes (bits 6:0 of every 32-bit instruction) ------------- */
#define OP_LOAD     0x03u
#define OP_MISC_MEM 0x0Fu /* fence, fence.i */
#define OP_OP_IMM   0x13u /* addi, slti, ... */
#define OP_AUIPC    0x17u
#define OP_STORE    0x23u
#define OP_OP       0x33u /* add, sub, ... and the M extension */
#define OP_LUI      0x37u
#define OP_BRANCH   0x63u
#define OP_JALR     0x67u
#define OP_JAL      0x6Fu
#define OP_SYSTEM   0x73u /* ecall, ebreak, mret, wfi, csr* */

/* Whole-instruction encodings of the SYSTEM instructions without operands. */
#define INSN_ECALL  0x00000073u
#define INSN_EBREAK 0x00100073u
#define INSN_MRET   0x30200073u
#define INSN_WFI    0x10500073u

/* ---- Exception codes written to mcause (privileged spec, table 3.6) --- */
#define CAUSE_MISALIGNED_FETCH    0u
#define CAUSE_FETCH_ACCESS_FAULT  1u
#define CAUSE_ILLEGAL_INSN        2u
#define CAUSE_BREAKPOINT          3u
#define CAUSE_MISALIGNED_LOAD     4u
#define CAUSE_LOAD_ACCESS_FAULT   5u
#define CAUSE_MISALIGNED_STORE    6u
#define CAUSE_STORE_ACCESS_FAULT  7u
#define CAUSE_ECALL_U             8u
#define CAUSE_ECALL_M            11u

/* Interrupts set the top bit of mcause; the rest is the interrupt number. */
#define CAUSE_INTERRUPT_FLAG     0x80000000u
#define IRQ_M_SOFT                3u
#define IRQ_M_TIMER               7u
#define IRQ_M_EXT                11u

/* ---- CSR addresses (privileged spec, tables 2.2 - 2.5) ----------------
 * Bits 11:10 of the address say whether the CSR is read-only (0b11);
 * bits 9:8 give the lowest privilege level allowed to access it. */
#define CSR_MSTATUS     0x300u
#define CSR_MISA        0x301u
#define CSR_MIE         0x304u
#define CSR_MTVEC       0x305u
#define CSR_MCOUNTEREN  0x306u
#define CSR_MSTATUSH    0x310u
#define CSR_MCOUNTINHIBIT 0x320u
#define CSR_MSCRATCH    0x340u
#define CSR_MEPC        0x341u
#define CSR_MCAUSE      0x342u
#define CSR_MTVAL       0x343u
#define CSR_MIP         0x344u
#define CSR_PMPCFG0     0x3A0u /* pmpcfg0..3   = 0x3A0..0x3A3 */
#define CSR_PMPADDR0    0x3B0u /* pmpaddr0..15 = 0x3B0..0x3BF */
#define CSR_TSELECT     0x7A0u /* debug triggers: we implement none */
#define CSR_TDATA1      0x7A1u
#define CSR_TDATA2      0x7A2u
#define CSR_MCYCLE      0xB00u
#define CSR_MINSTRET    0xB02u
#define CSR_MCYCLEH     0xB80u
#define CSR_MINSTRETH   0xB82u
#define CSR_CYCLE       0xC00u /* user-level read-only shadows */
#define CSR_TIME        0xC01u
#define CSR_INSTRET     0xC02u
#define CSR_CYCLEH      0xC80u
#define CSR_TIMEH       0xC81u
#define CSR_INSTRETH    0xC82u
#define CSR_MVENDORID   0xF11u
#define CSR_MARCHID     0xF12u
#define CSR_MIMPID      0xF13u
#define CSR_MHARTID     0xF14u
#define CSR_MCONFIGPTR  0xF15u

/* ---- mstatus fields (privileged spec, section 3.1.6) ------------------ */
#define MSTATUS_MIE        (1u << 3)  /* global M-mode interrupt enable */
#define MSTATUS_MPIE       (1u << 7)  /* MIE before the last trap */
#define MSTATUS_MPP_SHIFT  11
#define MSTATUS_MPP        (3u << MSTATUS_MPP_SHIFT) /* mode before trap */
#define MSTATUS_TW         (1u << 21) /* timeout wait: trap WFI below M */

/* ---- mie / mip bits --------------------------------------------------- */
#define MIP_MSIP (1u << IRQ_M_SOFT)
#define MIP_MTIP (1u << IRQ_M_TIMER)
#define MIP_MEIP (1u << IRQ_M_EXT)

/* ---- misa: MXL=1 (RV32) in bits 31:30, one bit per extension letter -- */
#define MISA_MXL_32  (1u << 30)
#define MISA_EXT(c)  (1u << ((c) - 'A'))

#endif /* TT_RISCV_H */
