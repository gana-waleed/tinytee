/*
 * console.h - monitor output through the UART, and ending the run.
 *
 * Only the monitor talks to the hardware directly. PMP gives the app no
 * access to the UART or the test finisher; it has to ask the monitor.
 */
#ifndef TT_CONSOLE_H
#define TT_CONSOLE_H

#include <stdint.h>

void con_putc(char c);
void con_puts(const char *s);
void con_write(const char *buf, uint32_t len);
void con_hex32(uint32_t v);                     /* "0x0000abcd" */
void con_dec(uint32_t v);                       /* "1234" */
void con_hex_bytes(const uint8_t *p, uint32_t n); /* "a1b2c3..." */

/* Stop the board through the test finisher with the given exit code. */
void board_exit(uint32_t code) __attribute__((noreturn));

#endif /* TT_CONSOLE_H */
