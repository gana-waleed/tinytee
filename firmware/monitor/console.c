/*
 * console.c - tiny formatted output for the monitor (no printf).
 */
#include "console.h"

#include "platform.h"

static const char tt_hex_digits[] = "0123456789abcdef";

void con_putc(char c)
{
    /* volatile: every store must really happen, in order - it is a device
     * register, not memory the compiler may cache or merge. */
    volatile uint8_t *thr = (volatile uint8_t *)(TT_UART_BASE + TT_UART_THR);

    *thr = (uint8_t)c;
}

void con_puts(const char *s)
{
    while (*s != '\0') {
        con_putc(*s++);
    }
}

void con_write(const char *buf, uint32_t len)
{
    uint32_t i;

    for (i = 0; i < len; i++) {
        con_putc(buf[i]);
    }
}

void con_hex32(uint32_t v)
{
    int shift;

    con_puts("0x");
    for (shift = 28; shift >= 0; shift -= 4) {
        con_putc(tt_hex_digits[(v >> shift) & 0xFu]);
    }
}

void con_dec(uint32_t v)
{
    char digits[10]; /* 2^32 - 1 has 10 decimal digits */
    int n = 0;

    do {
        digits[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    while (n > 0) {
        con_putc(digits[--n]);
    }
}

void con_hex_bytes(const uint8_t *p, uint32_t n)
{
    uint32_t i;

    for (i = 0; i < n; i++) {
        con_putc(tt_hex_digits[p[i] >> 4]);
        con_putc(tt_hex_digits[p[i] & 0xFu]);
    }
}

void board_exit(uint32_t code)
{
    volatile uint32_t *finisher = (volatile uint32_t *)TT_FINISHER_BASE;

    *finisher = (code == 0) ? TT_FINISHER_PASS
                            : ((code << 16) | TT_FINISHER_FAIL);
    for (;;) {
        /* not reached: the emulator stops on the store above */
    }
}
