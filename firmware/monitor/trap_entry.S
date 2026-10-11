/*
 * trap_entry.S - the monitor's trap vector and the drop to U-mode.
 *
 * Every trap (ecall, fault, interrupt) jumps here in M-mode with the
 * app's registers still live. We must save them before running any C
 * code, and we must not trust the app's stack pointer: the app could
 * point sp at the key vault or at nothing at all. So the very first
 * instruction switches to the monitor's own stack, using mscratch:
 *
 *   while the app runs:      mscratch = top of the monitor stack
 *   while the monitor runs:  mscratch = 0
 *
 * "csrrw sp, mscratch, sp" swaps the two in one instruction, without
 * needing a free register.
 */
#define FRAME_SIZE  144   /* 32 regs + mepc = 132 bytes, rounded up to the
                             16-byte stack alignment the RISC-V ABI wants */
#define MEPC_OFFSET 128
#define MSTATUS_MPP 0x1800

    .section .text
    .globl trap_entry
    .align 2                      /* mtvec needs a 4-byte aligned address */
trap_entry:
    csrrw   sp, mscratch, sp      /* sp = monitor stack, mscratch = app sp */
    beqz    sp, from_machine      /* mscratch was 0: trap inside the monitor */

    addi    sp, sp, -FRAME_SIZE
    sw      x1,   1*4(sp)
    sw      x3,   3*4(sp)
    sw      x4,   4*4(sp)
    sw      x5,   5*4(sp)
    sw      x6,   6*4(sp)
    sw      x7,   7*4(sp)
    sw      x8,   8*4(sp)
    sw      x9,   9*4(sp)
    sw      x10, 10*4(sp)
    sw      x11, 11*4(sp)
    sw      x12, 12*4(sp)
    sw      x13, 13*4(sp)
    sw      x14, 14*4(sp)
    sw      x15, 15*4(sp)
    sw      x16, 16*4(sp)
    sw      x17, 17*4(sp)
    sw      x18, 18*4(sp)
    sw      x19, 19*4(sp)
    sw      x20, 20*4(sp)
    sw      x21, 21*4(sp)
    sw      x22, 22*4(sp)
    sw      x23, 23*4(sp)
    sw      x24, 24*4(sp)
    sw      x25, 25*4(sp)
    sw      x26, 26*4(sp)
    sw      x27, 27*4(sp)
    sw      x28, 28*4(sp)
    sw      x29, 29*4(sp)
    sw      x30, 30*4(sp)
    sw      x31, 31*4(sp)
    csrr    t0, mscratch          /* the app's sp (x2) */
    sw      t0,   2*4(sp)
    csrw    mscratch, zero        /* we are the monitor now */
    csrr    t0, mepc
    sw      t0, MEPC_OFFSET(sp)

    mv      a0, sp                /* monitor_trap(trap_frame_t *frame) */
    call    monitor_trap

    lw      t0, MEPC_OFFSET(sp)   /* the handler may have advanced it */
    csrw    mepc, t0
    addi    t0, sp, FRAME_SIZE    /* = top of the monitor stack */
    csrw    mscratch, t0          /* ready for the next trap from U-mode */
    lw      x1,   1*4(sp)
    lw      x3,   3*4(sp)
    lw      x4,   4*4(sp)
    lw      x5,   5*4(sp)
    lw      x6,   6*4(sp)
    lw      x7,   7*4(sp)
    lw      x8,   8*4(sp)
    lw      x9,   9*4(sp)
    lw      x10, 10*4(sp)
    lw      x11, 11*4(sp)
    lw      x12, 12*4(sp)
    lw      x13, 13*4(sp)
    lw      x14, 14*4(sp)
    lw      x15, 15*4(sp)
    lw      x16, 16*4(sp)
    lw      x17, 17*4(sp)
    lw      x18, 18*4(sp)
    lw      x19, 19*4(sp)
    lw      x20, 20*4(sp)
    lw      x21, 21*4(sp)
    lw      x22, 22*4(sp)
    lw      x23, 23*4(sp)
    lw      x24, 24*4(sp)
    lw      x25, 25*4(sp)
    lw      x26, 26*4(sp)
    lw      x27, 27*4(sp)
    lw      x28, 28*4(sp)
    lw      x29, 29*4(sp)
    lw      x30, 30*4(sp)
    lw      x31, 31*4(sp)
    lw      sp,   2*4(sp)         /* last: back on the app's stack */
    mret                          /* priv <- MPP (U), pc <- mepc */

from_machine:
    csrrw   sp, mscratch, sp      /* undo the swap: sp = monitor sp again */
    call    monitor_trap_from_m   /* reports and stops the board */
1:  j       1b

/*
 * void enter_user(uint32_t entry, uint32_t arg0, uint32_t monitor_sp)
 *
 * mret "returns" to the mode in mstatus.MPP at the address in mepc, so to
 * start the app we set MPP = U and mepc = entry and execute mret.
 */
    .globl enter_user
enter_user:
    csrw    mepc, a0
    csrw    mscratch, a2
    li      t0, MSTATUS_MPP
    csrc    mstatus, t0           /* MPP = 0 = U-mode */
    mv      a0, a1                /* the app's only argument */

    /* Clear every other register so no monitor value (pointers, data
     * derived from the key) is handed to untrusted code. */
    li      x1, 0
    li      x2, 0
    li      x3, 0
    li      x4, 0
    li      x5, 0
    li      x6, 0
    li      x7, 0
    li      x8, 0
    li      x9, 0
    li      x11, 0
    li      x12, 0
    li      x13, 0
    li      x14, 0
    li      x15, 0
    li      x16, 0
    li      x17, 0
    li      x18, 0
    li      x19, 0
    li      x20, 0
    li      x21, 0
    li      x22, 0
    li      x23, 0
    li      x24, 0
    li      x25, 0
    li      x26, 0
    li      x27, 0
    li      x28, 0
    li      x29, 0
    li      x30, 0
    li      x31, 0
    mret
