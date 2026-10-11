/*
 * syscalls.c - what the monitor does when the app traps into M-mode.
 *
 *   ecall from U-mode      -> run the requested service, return to the app
 *   timer interrupt        -> the app used up its budget: kill it
 *   any other exception    -> the app did something forbidden: report the
 *                             cause and faulting address, kill it
 *
 * Every pointer the app passes is checked with uaccess.c BEFORE the
 * monitor touches it (see uaccess.h for why).
 */
#include <stdint.h>

#include "console.h"
#include "ct.h"
#include "hmac_sha256.h"
#include "layout.h"
#include "mem.h"
#include "monitor.h"
#include "platform.h"
#include "riscv_csr.h"
#include "tee_abi.h"
#include "uaccess.h"

/* The app gets back a signed error code in a0. */
static void set_result(trap_frame_t *f, int32_t result)
{
    f->regs[REG_A0] = (uint32_t)result;
}

static const char *cause_name(uint32_t cause)
{
    switch (cause) {
    case MCAUSE_MISALIGNED_FETCH: return "instruction address misaligned";
    case MCAUSE_FETCH_FAULT:      return "instruction access fault";
    case MCAUSE_ILLEGAL_INSN:     return "illegal instruction";
    case MCAUSE_BREAKPOINT:       return "breakpoint";
    case MCAUSE_MISALIGNED_LOAD:  return "load address misaligned";
    case MCAUSE_LOAD_FAULT:       return "load access fault";
    case MCAUSE_MISALIGNED_STORE: return "store address misaligned";
    case MCAUSE_STORE_FAULT:      return "store access fault";
    default:                      return "unexpected exception";
    }
}

/* Name the memory region an address falls in, for fault reports. */
static const char *region_name(uint32_t addr)
{
    if (tee_range_within(addr, 1, MON_TEXT_BASE, MON_TEXT_SIZE)) {
        return "monitor code";
    }
    if (tee_range_within(addr, 1, MON_DATA_BASE, MON_DATA_SIZE)) {
        return "monitor data/stack";
    }
    if (tee_range_within(addr, 1, VAULT_BASE, VAULT_SIZE)) {
        return "KEY VAULT";
    }
    if (tee_range_within(addr, 1, APP_TEXT_BASE, APP_TEXT_SIZE)) {
        return "app code";
    }
    if (tee_range_within(addr, 1, APP_DATA_BASE, APP_DATA_SIZE)) {
        return "app data/stack";
    }
    if (tee_range_within(addr, 1, TT_RAM_BASE, TT_RAM_SIZE)) {
        return "unassigned RAM";
    }
    if (tee_range_within(addr, 1, TT_UART_BASE, TT_UART_SIZE)) {
        return "UART registers";
    }
    return "device or unmapped address";
}

static void log_line(const char *label, uint32_t value, const char *note)
{
    con_puts("[monitor]   ");
    con_puts(label);
    con_hex32(value);
    if (note != NULL) {
        con_puts(" (");
        con_puts(note);
        con_puts(")");
    }
    con_putc('\n');
}

static void kill_app(const trap_frame_t *f, uint32_t cause, uint32_t tval)
{
    con_puts("[monitor] FAULT in app: ");
    con_puts(cause_name(cause));
    con_puts(" (mcause ");
    con_dec(cause);
    con_puts(")\n");
    log_line("pc      = ", f->mepc, region_name(f->mepc));

    switch (cause) {
    case MCAUSE_LOAD_FAULT:
    case MCAUSE_STORE_FAULT:
    case MCAUSE_FETCH_FAULT:
        /* mtval holds the address PMP refused. */
        log_line("address = ", tval, region_name(tval));
        con_puts("[monitor] PMP blocked the access before it reached "
                 "memory\n");
        break;
    case MCAUSE_MISALIGNED_LOAD:
    case MCAUSE_MISALIGNED_STORE:
    case MCAUSE_MISALIGNED_FETCH:
        log_line("address = ", tval, region_name(tval));
        break;
    case MCAUSE_ILLEGAL_INSN:
        /* mtval holds the instruction word. */
        log_line("insn    = ", tval, "not allowed in U-mode");
        break;
    default:
        break;
    }
    con_puts("[monitor] terminating the app\n");
    board_exit(TEE_EXIT_APP_FAULT);
}

/* Log a rejected buffer (the app is told TEE_ERR_BAD_POINTER). */
static void log_rejected(const char *service, const char *what,
                         uint32_t addr, uint32_t len)
{
    con_puts("[monitor] ");
    con_puts(service);
    con_puts(": rejected ");
    con_puts(what);
    con_puts(" buffer [");
    con_hex32(addr);
    con_puts(", +");
    if (len < 0x10000u) {
        con_dec(len);
    } else {
        con_hex32(len);
    }
    con_puts(") - not inside app memory (starts in ");
    con_puts(region_name(addr));
    con_puts(")\n");
}

/* print(buf, len): write app bytes to the console. */
static void sys_print(trap_frame_t *f)
{
    uint32_t buf = f->regs[REG_A0];
    uint32_t len = f->regs[REG_A1];

    if (!tee_app_can_read(buf, len)) {
        log_rejected("print", "source", buf, len);
        set_result(f, TEE_ERR_BAD_POINTER);
        return;
    }
    con_write((const char *)(uintptr_t)buf, len);
    set_result(f, TEE_OK);
}

/* mac(msg, len, out): out = HMAC-SHA256(vault key, msg). The key is used
 * here, in M-mode, and never copied anywhere the app can reach. */
static void sys_mac(trap_frame_t *f)
{
    uint32_t msg = f->regs[REG_A0];
    uint32_t len = f->regs[REG_A1];
    uint32_t out = f->regs[REG_A2];
    uint8_t tag[TEE_MAC_SIZE];

    if (!tee_app_can_read(msg, len)) {
        log_rejected("mac", "message", msg, len);
        set_result(f, TEE_ERR_BAD_POINTER);
        return;
    }
    if (!tee_app_can_write(out, TEE_MAC_SIZE)) {
        log_rejected("mac", "output", out, TEE_MAC_SIZE);
        set_result(f, TEE_ERR_BAD_POINTER);
        return;
    }
    fs_hmac_sha256(tee_vault_key, VAULT_KEY_SIZE,
                   (const uint8_t *)(uintptr_t)msg, len, tag);
    memcpy((void *)(uintptr_t)out, tag, sizeof tag);
    fs_secure_zero(tag, sizeof tag);
    set_result(f, TEE_OK);
}

static void sys_exit(const trap_frame_t *f)
{
    uint32_t code = f->regs[REG_A0];

    if (code > TEE_EXIT_APP_MAX) {
        code = TEE_EXIT_APP_MAX; /* 100+ are reserved for the monitor */
    }
    con_puts("[monitor] app exited with code ");
    con_dec(code);
    con_putc('\n');
    board_exit(code);
}

/* The app's __stack_chk_fail() lands here: a function's canary was
 * overwritten, i.e. a stack buffer overflow already happened. The app's
 * state can no longer be trusted - do not return to it. */
static void sys_stack_fail(const trap_frame_t *f)
{
    con_puts("[monitor] STACK SMASHING DETECTED in the app\n");
    /* a0 = the pc of the failed check (the call to __stack_chk_fail in
     * the epilogue of the function whose canary was overwritten). */
    log_line("failed canary check at pc ",
             f->regs[REG_A0], region_name(f->regs[REG_A0]));
    con_puts("[monitor] terminating the app before the corrupted return "
             "address is used\n");
    board_exit(TEE_EXIT_STACK_SMASH);
}

static void handle_ecall(trap_frame_t *f)
{
    switch (f->regs[REG_A7]) {
    case TEE_SYS_PRINT:      sys_print(f); break;
    case TEE_SYS_MAC:        sys_mac(f); break;
    case TEE_SYS_EXIT:       sys_exit(f); break;
    case TEE_SYS_STACK_FAIL: sys_stack_fail(f); break;
    default:                 set_result(f, TEE_ERR_NO_SUCH_CALL); break;
    }
}

void monitor_trap(trap_frame_t *f)
{
    uint32_t cause, tval;

    CSR_READ(mcause, cause);
    CSR_READ(mtval, tval);

    if (cause == MCAUSE_ECALL_U) {
        f->mepc += 4; /* resume AFTER the ecall, not on it again */
        handle_ecall(f);
        return;
    }
    if (cause == MCAUSE_M_TIMER_IRQ) {
        con_puts("[monitor] WATCHDOG: the app used up its CPU budget\n");
        log_line("pc      = ", f->mepc, region_name(f->mepc));
        con_puts("[monitor] terminating the app\n");
        board_exit(TEE_EXIT_WATCHDOG);
    }
    kill_app(f, cause, tval);
}

/* A trap while the monitor itself was running is a monitor bug. There is
 * no safe way to continue, so report and stop the whole board. */
void monitor_trap_from_m(void)
{
    uint32_t cause, epc, tval;

    CSR_READ(mcause, cause);
    CSR_READ(mepc, epc);
    CSR_READ(mtval, tval);
    con_puts("[monitor] PANIC: trap inside the monitor, mcause=");
    con_hex32(cause);
    con_puts(" mepc=");
    con_hex32(epc);
    con_puts(" mtval=");
    con_hex32(tval);
    con_putc('\n');
    board_exit(TEE_EXIT_MONITOR_PANIC);
}
