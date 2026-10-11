/*
 * platform.h - the physical memory map of the emulated board.
 *
 * Shared by the emulator (which implements these devices) and by the
 * firmware (which uses them), so both sides always agree on addresses.
 * Only plain #defines: this header is compiled both by gcc for the host
 * and by clang for RV32.
 *
 * The addresses deliberately follow the convention of QEMU's "virt" board
 * (RAM at 0x8000_0000, a 16550-style UART at 0x1000_0000, the SiFive test
 * finisher at 0x0010_0000, a CLINT at 0x0200_0000), which is also what
 * most RISC-V bare-metal examples assume.
 *
 *   0x0010_0000  test finisher   write: end the simulation with a code
 *   0x0200_0000  CLINT           mtimecmp at +0x4000, mtime at +0xBFF8
 *   0x1000_0000  UART            write a byte to +0 to print it
 *   0x8000_0000  RAM             1 MiB
 */
#ifndef TT_PLATFORM_H
#define TT_PLATFORM_H

#define TT_RAM_BASE        0x80000000u
#define TT_RAM_SIZE        0x00100000u /* 1 MiB */

#define TT_UART_BASE       0x10000000u
#define TT_UART_SIZE       0x100u
#define TT_UART_THR        0x0u  /* transmit holding register (write) */
#define TT_UART_LSR        0x5u  /* line status register (read) */
#define TT_UART_LSR_TX_IDLE 0x60u /* "transmitter empty": always ready */

#define TT_FINISHER_BASE   0x00100000u
#define TT_FINISHER_SIZE   0x1000u
/* Write (code << 16) | FAIL to exit with `code`, or PASS to exit with 0. */
#define TT_FINISHER_PASS   0x5555u
#define TT_FINISHER_FAIL   0x3333u

#define TT_CLINT_BASE      0x02000000u
#define TT_CLINT_SIZE      0x10000u
#define TT_CLINT_MTIMECMP  0x4000u /* 64-bit, as two 32-bit halves */
#define TT_CLINT_MTIME     0xBFF8u /* 64-bit, as two 32-bit halves */

#endif /* TT_PLATFORM_H */
