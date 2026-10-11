/*
 * monitor.h - internal interfaces of the secure monitor.
 */
#ifndef TT_MONITOR_H
#define TT_MONITOR_H

#include <stdint.h>

/* Register indices into trap_frame_t.regs (ABI names). */
#define REG_RA 1
#define REG_SP 2
#define REG_A0 10
#define REG_A1 11
#define REG_A2 12
#define REG_A7 17

/* The app's registers, saved by trap_entry.S when it traps into M-mode.
 * The C handler reads the ecall arguments from here and writes the result
 * into regs[REG_A0]; trap_entry.S restores everything on the way out.
 * Layout is shared with trap_entry.S: regs[i] at offset 4*i, mepc at 128. */
typedef struct {
    uint32_t regs[32];  /* regs[0] (x0) is unused */
    uint32_t mepc;      /* where to resume the app */
} trap_frame_t;

/* The device key, in its own PMP-protected section (vault.c). */
#define VAULT_KEY_SIZE 32
extern const uint8_t tee_vault_key[VAULT_KEY_SIZE];

/* Top of the monitor stack (from the linker script). */
extern char __mon_stack_top[];

/* C entry points called from assembly. */
void monitor_main(void) __attribute__((noreturn));
void monitor_trap(trap_frame_t *frame);
void monitor_trap_from_m(void) __attribute__((noreturn));

/* trap_entry.S: switch to U-mode at `entry` with a0 = arg0 and all other
 * registers cleared. `monitor_sp` is the stack the next trap will use. */
void enter_user(uint32_t entry, uint32_t arg0, uint32_t monitor_sp)
    __attribute__((noreturn));

#endif /* TT_MONITOR_H */
