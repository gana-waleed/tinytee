/*
 * tee_abi.h - the contract between the secure monitor and its apps.
 *
 * An app requests a service with the `ecall` instruction:
 *
 *   a7 = service number (TEE_SYS_*)
 *   a0, a1, a2 = arguments
 *   a0 = result after the call (TEE_OK or a negative TEE_ERR_*)
 *
 * which mirrors the Linux/RISC-V system-call convention. ecall traps into
 * M-mode with mcause = 8 ("environment call from U-mode"); the monitor
 * reads the registers from the saved trap frame, does the work, writes a0
 * and returns to the instruction after the ecall.
 *
 * Only #defines, so assembly files (crt0.S) can include it too.
 */
#ifndef TT_TEE_ABI_H
#define TT_TEE_ABI_H

/* ---- Services (a7) ---- */
#define TEE_SYS_PRINT       1 /* print(buf, len)                         */
#define TEE_SYS_EXIT        2 /* exit(code): end the app                 */
#define TEE_SYS_MAC         3 /* mac(msg, len, out[32]): HMAC-SHA256
                                 of msg with the vault key               */
#define TEE_SYS_STACK_FAIL  4 /* report a corrupted stack canary         */

/* ---- Results (a0) ---- */
#define TEE_OK                0
#define TEE_ERR_BAD_POINTER (-1) /* a buffer is not app-accessible memory */
#define TEE_ERR_NO_SUCH_CALL (-2)

#define TEE_MAC_SIZE 32

/* ---- Simulation exit codes ----
 * One app runs per boot, so "terminate the app" ends the simulation.
 * Apps may exit with 0..99 (larger values are reported as 99); the
 * monitor uses 100+ when it has to kill the app. */
#define TEE_EXIT_APP_MAX        99
#define TEE_EXIT_APP_FAULT     100 /* access fault, illegal instruction...*/
#define TEE_EXIT_STACK_SMASH   101 /* __stack_chk_fail was called        */
#define TEE_EXIT_WATCHDOG      102 /* app exceeded its CPU-time budget    */
#define TEE_EXIT_MONITOR_PANIC 103 /* unexpected trap inside the monitor  */

#endif /* TT_TEE_ABI_H */
