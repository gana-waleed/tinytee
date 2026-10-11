/*
 * monitor.c - secure boot of the TEE: lock down memory, then start the app.
 *
 * Boot sequence (all in M-mode, before any untrusted code exists):
 *   1. program PMP so U-mode can only touch the app's own memory
 *   2. prove the lock works (try to undo it; the hardware must refuse)
 *   3. derive the app's stack-protector canary from the vault key
 *   4. arm a watchdog timer so a hung app cannot hold the CPU forever
 *   5. mret into U-mode at the app's entry point
 *
 * ---- PMP plan (lowest entry number wins) ----
 *
 *   0  monitor code  NAPOT 32 KiB  L R-X  locked: not writable by anyone,
 *                                         not even M-mode, until reset
 *   1  monitor data  NAPOT 16 KiB  - - -  U-mode denied, M-mode allowed
 *   2  key vault     NAPOT  4 KiB  - - -  U-mode denied, M-mode allowed
 *   3  (OFF)         address = bottom of the app's code, for entry 4
 *   4  app code      TOR           R-X    the app can run but not modify it
 *   5  app data      TOR           RW-    the app can modify but not run it
 *   -  anything else: no match -> denied for U-mode (default deny)
 *
 * Design trade-off of entry 0: with standard PMP a LOCKED entry applies
 * the same permissions to every mode, so U-mode can also read and execute
 * the monitor's code. That is harmless here: code is not secret (the key
 * is in the vault, see vault.c), and executing monitor code in U-mode
 * gives no privilege - privilege belongs to the mode, not to the code.
 * Making it locked buys immutability against monitor bugs. The Smepmp
 * extension (mseccfg.MML) removes this trade-off; see the README roadmap.
 */
#include <stdint.h>

#include "console.h"
#include "ct.h"
#include "hmac_sha256.h"
#include "layout.h"
#include "monitor.h"
#include "platform.h"
#include "riscv_csr.h"
#include "tee_abi.h"

/* Watchdog budget in timer ticks (on tinytee one tick = one instruction).
 * 0 disables the watchdog (used by the benchmark image). */
#ifndef TEE_APP_BUDGET_TICKS
#define TEE_APP_BUDGET_TICKS 10000000u
#endif

/* PMP configuration bytes for the plan above. */
#define CFG_MON_TEXT (PMP_L | PMP_NAPOT | PMP_R | PMP_X)
#define CFG_MON_DATA (PMP_NAPOT)
#define CFG_VAULT    (PMP_NAPOT)
#define CFG_TOR_BASE (PMP_OFF)
#define CFG_APP_TEXT (PMP_TOR | PMP_R | PMP_X)
#define CFG_APP_DATA (PMP_TOR | PMP_R | PMP_W)

/* NAPOT encoding: pmpaddr = (base >> 2) | (size / 8 - 1).
 * The trailing 1 bits say how big the region is. Requires size to be a
 * power of two >= 8 and base to be aligned to size. */
static uint32_t pmp_napot(uint32_t base, uint32_t size)
{
    return (base >> 2) | ((size >> 3) - 1u);
}

static void pmp_setup(void)
{
    CSR_WRITE(pmpaddr0, pmp_napot(MON_TEXT_BASE, MON_TEXT_SIZE));
    CSR_WRITE(pmpaddr1, pmp_napot(MON_DATA_BASE, MON_DATA_SIZE));
    CSR_WRITE(pmpaddr2, pmp_napot(VAULT_BASE, VAULT_SIZE));
    /* TOR entries use the PREVIOUS entry's pmpaddr as their bottom. */
    CSR_WRITE(pmpaddr3, (uint32_t)APP_TEXT_BASE >> 2);
    CSR_WRITE(pmpaddr4, (uint32_t)APP_DATA_BASE >> 2);
    CSR_WRITE(pmpaddr5, (uint32_t)APP_END >> 2);

    /* pmpcfg1 holds entries 4..7, pmpcfg0 entries 0..3 (entry 0 in the
     * low byte). pmpcfg0 is written last: once entry 0 is locked, its
     * byte and pmpaddr0 can never change again. */
    CSR_WRITE(pmpcfg1, CFG_APP_TEXT | (CFG_APP_DATA << 8));
    CSR_WRITE(pmpcfg0, CFG_MON_TEXT | (CFG_MON_DATA << 8) |
                       (CFG_VAULT << 16) | ((uint32_t)CFG_TOR_BASE << 24));

    /* Apps may not read cycle/time/instret: precise timers are the raw
     * material of timing side-channel attacks. (0 is also the reset value;
     * written explicitly to document the decision.) */
    CSR_WRITE(mcounteren, 0);
}

/* Configuration byte of PMP entry `index` (0..7), read back from the CSRs
 * so the boot log shows what the hardware really holds. */
static uint8_t pmp_read_cfg(unsigned index)
{
    uint32_t cfg;

    if (index < 4) {
        CSR_READ(pmpcfg0, cfg);
    } else {
        CSR_READ(pmpcfg1, cfg);
    }
    return (uint8_t)(cfg >> (8u * (index % 4u)));
}

static void pmp_print_entry(unsigned index, uint32_t base, uint32_t size,
                            const char *what)
{
    uint8_t cfg = pmp_read_cfg(index);
    uint8_t mode = cfg & PMP_A_MASK;

    con_puts("[monitor]   ");
    con_dec(index);
    con_puts("  ");
    con_hex32(base);
    con_puts("..");
    con_hex32(base + size - 1u);
    con_puts(mode == PMP_NAPOT ? "  NAPOT " : "  TOR   "); /* the two we use */
    con_putc((cfg & PMP_L) ? 'L' : '-');
    con_putc(' ');
    con_putc((cfg & PMP_R) ? 'r' : '-');
    con_putc((cfg & PMP_W) ? 'w' : '-');
    con_putc((cfg & PMP_X) ? 'x' : '-');
    con_puts("  ");
    con_puts(what);
    con_putc('\n');
}

static void pmp_print(void)
{
    con_puts("[monitor] PMP configured (U-mode is denied everything else):\n");
    pmp_print_entry(0, MON_TEXT_BASE, MON_TEXT_SIZE, "monitor code (locked)");
    pmp_print_entry(1, MON_DATA_BASE, MON_DATA_SIZE, "monitor data + stack");
    pmp_print_entry(2, VAULT_BASE, VAULT_SIZE, "key vault");
    pmp_print_entry(4, APP_TEXT_BASE, APP_TEXT_SIZE, "app code");
    pmp_print_entry(5, APP_DATA_BASE, APP_DATA_SIZE, "app data + stack");
}

/* Behave like a buggy (or compromised) monitor that tries to make its own
 * code writable and to move the region. Because entry 0 is locked, the
 * hardware must ignore both writes. If it did not, we refuse to continue. */
static void pmp_lock_selftest(void)
{
    uint32_t cfg_before, cfg_after, addr_before, addr_after;

    CSR_READ(pmpcfg0, cfg_before);
    CSR_READ(pmpaddr0, addr_before);
    CSR_WRITE(pmpcfg0,
              (cfg_before & ~0xFFu) | PMP_NAPOT | PMP_R | PMP_W | PMP_X);
    CSR_WRITE(pmpaddr0, 0);
    CSR_READ(pmpcfg0, cfg_after);
    CSR_READ(pmpaddr0, addr_after);

    con_puts("[monitor] lock self-test: tried to make entry 0 RWX -> ");
    if (cfg_after != cfg_before || addr_after != addr_before) {
        con_puts("IT CHANGED. Lock is broken, refusing to boot.\n");
        board_exit(TEE_EXIT_MONITOR_PANIC);
    }
    con_puts("write ignored, entry still locked\n");
}

/* Stack-protector canary for the app: the first 4 bytes of
 * HMAC(vault key, "tinytee stack canary"), with the lowest byte forced to
 * zero. The zero byte is a "terminator canary": string functions such as
 * strcpy stop at a NUL, so an overflow through them cannot write a
 * matching canary back. Device-unique and unknown to the app in advance;
 * a real device would also mix in a per-boot random number (TRNG). */
static uint32_t derive_canary(void)
{
    static const char label[] = "tinytee stack canary";
    uint8_t mac[32];
    uint32_t canary;

    fs_hmac_sha256(tee_vault_key, VAULT_KEY_SIZE, (const uint8_t *)label,
                   sizeof label - 1u, mac);
    canary = (uint32_t)mac[1] << 8 | (uint32_t)mac[2] << 16 |
             (uint32_t)mac[3] << 24;
    fs_secure_zero(mac, sizeof mac);
    return canary;
}

/* Read the 64-bit mtime on a 32-bit core: read high, low, high again and
 * retry if the high half changed (the low half wrapped in between). */
static uint64_t read_mtime(void)
{
    volatile uint32_t *mtime =
        (volatile uint32_t *)(TT_CLINT_BASE + TT_CLINT_MTIME);
    uint32_t hi, lo;

    do {
        hi = mtime[1];
        lo = mtime[0];
    } while (mtime[1] != hi);
    return ((uint64_t)hi << 32) | lo;
}

/* Arm the CLINT so a timer interrupt arrives after the app's budget.
 * M-level interrupts are always taken while in U-mode (mstatus.MIE only
 * gates them inside M-mode), so the app cannot mask the watchdog. */
static void watchdog_arm(void)
{
    volatile uint32_t *cmp =
        (volatile uint32_t *)(TT_CLINT_BASE + TT_CLINT_MTIMECMP);
    uint64_t deadline;

    if (TEE_APP_BUDGET_TICKS == 0) {
        con_puts("[monitor] watchdog disabled for this image\n");
        return;
    }
    deadline = read_mtime() + TEE_APP_BUDGET_TICKS;
    /* Standard 3-step update: park the low half at the maximum first, so
     * no intermediate value can trigger an early interrupt. */
    cmp[0] = 0xFFFFFFFFu;
    cmp[1] = (uint32_t)(deadline >> 32);
    cmp[0] = (uint32_t)deadline;
    CSR_SET(mie, MIE_MTIE);
    con_puts("[monitor] watchdog armed: app budget ");
    con_dec(TEE_APP_BUDGET_TICKS);
    con_puts(" timer ticks\n");
}

void monitor_main(void)
{
    uint32_t canary;

    con_puts("[monitor] TinyTEE secure monitor booting in M-mode\n");
    pmp_setup();
    pmp_print();
    pmp_lock_selftest();
    canary = derive_canary();
    watchdog_arm();
    con_puts("[monitor] dropping to U-mode, app entry ");
    con_hex32(APP_TEXT_BASE);
    con_puts("\n");
    enter_user(APP_TEXT_BASE, canary, (uint32_t)(uintptr_t)__mon_stack_top);
}
