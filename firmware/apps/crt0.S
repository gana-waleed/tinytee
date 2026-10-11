/*
 * crt0.S - start-up code of every U-mode app ("C runtime zero").
 *
 * The monitor enters here in U-mode with a0 = the stack-protector canary
 * and every other register cleared. We set up our own stack, zero .bss,
 * install the canary, call main() and pass its return value to exit.
 */
#include "tee_abi.h"

    .section .text.start, "ax"
    .globl _start
_start:
    mv      s0, a0                  /* keep the canary safe in s0 */
    la      sp, __app_stack_top

    /* Zero .bss FIRST: __stack_chk_guard itself lives in .bss, so storing
     * the canary before this loop would wipe it again. */
    la      t0, __bss_start
    la      t1, __bss_end
1:  bgeu    t0, t1, 2f
    sw      zero, 0(t0)
    addi    t0, t0, 4
    j       1b
2:
    la      t0, __stack_chk_guard
    sw      s0, 0(t0)

    call    main
    li      a7, TEE_SYS_EXIT        /* exit(main's return value in a0) */
    ecall
3:  j       3b                      /* exit never returns */
