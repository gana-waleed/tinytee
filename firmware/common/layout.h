/*
 * layout.h - where the monitor, the key vault and the app live in RAM.
 *
 * This is the single source of truth for the TEE's memory layout. It is
 * included by the monitor's C code (to program PMP and validate app
 * pointers), by the apps, by the host-side tests, AND by the linker
 * scripts (monitor.ld.S / app.ld.S are run through the C preprocessor).
 * That is why the numbers carry no 'u' suffix: a linker script would not
 * understand it.
 *
 *   0x8000_0000 +-----------------------+  PMP 0: NAPOT 32 KiB, LOCKED, R-X
 *               | monitor code + rodata |  immutable even for M-mode
 *   0x8000_8000 +-----------------------+  PMP 1: NAPOT 16 KiB, no U access
 *               | monitor data + stack  |
 *   0x8000_C000 +-----------------------+  PMP 2: NAPOT 4 KiB, no U access
 *               | KEY VAULT             |  the device secret
 *   0x8000_D000 +-----------------------+  (unused, no U access)
 *   0x8001_0000 +-----------------------+  PMP 3+4: TOR, U: R-X
 *               | app code + rodata     |
 *   0x8001_8000 +-----------------------+  PMP 5: TOR, U: RW-
 *               | app data + stack      |
 *   0x8002_0000 +-----------------------+  everything above: no U access
 *
 * NAPOT regions must be a power of two in size and aligned to their size,
 * which is why the monitor regions have these particular sizes/addresses.
 */
#ifndef TT_LAYOUT_H
#define TT_LAYOUT_H

#define MON_TEXT_BASE  0x80000000
#define MON_TEXT_SIZE  0x8000      /* 32 KiB */
#define MON_DATA_BASE  0x80008000
#define MON_DATA_SIZE  0x4000      /* 16 KiB */
#define VAULT_BASE     0x8000C000
#define VAULT_SIZE     0x1000      /* 4 KiB */

#define APP_TEXT_BASE  0x80010000  /* the app's entry point */
#define APP_TEXT_SIZE  0x8000      /* 32 KiB */
#define APP_DATA_BASE  0x80018000
#define APP_DATA_SIZE  0x8000      /* 32 KiB */
#define APP_END        0x80020000

#endif /* TT_LAYOUT_H */
