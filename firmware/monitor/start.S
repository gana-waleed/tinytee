/*
 * start.S - reset vector of the secure monitor.
 *
 * The hart comes out of reset in M-mode at the ELF entry point (_start,
 * placed first in the image at 0x8000_0000). Before any C code can run we
 * need a stack, a trap vector and a zeroed .bss.
 */
    .section .text.boot, "ax"
    .globl _start
_start:
    la      sp, __mon_stack_top     /* C needs a stack */

    la      t0, trap_entry          /* all traps go to trap_entry.S */
    csrw    mtvec, t0

    /* mscratch = 0 means "the trap came from M-mode" to trap_entry. */
    csrw    mscratch, zero

    /* Zero .bss: C expects uninitialised globals to start at zero. */
    la      t0, __bss_start
    la      t1, __bss_end
1:  bgeu    t0, t1, 2f
    sw      zero, 0(t0)
    addi    t0, t0, 4
    j       1b
2:
    call    monitor_main            /* never returns */
3:  j       3b
