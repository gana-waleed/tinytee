/*
 * tee_api.c - U-mode side of the monitor interface, plus the stack
 * protector's runtime support.
 */
#include "tee_api.h"

#include "mem.h"

/* The stack canary. -fstack-protector-strong makes the compiler copy it
 * into every function frame that has a local array, and compare it again
 * just before the function returns. crt0.S stores the value the monitor
 * derived for us. */
uint32_t __stack_chk_guard;

uint32_t tee_ecall(uint32_t service, uint32_t a0, uint32_t a1, uint32_t a2)
{
    /* Pin each value to the register the ABI (tee_abi.h) expects. */
    register uint32_t r_a0 __asm__("a0") = a0;
    register uint32_t r_a1 __asm__("a1") = a1;
    register uint32_t r_a2 __asm__("a2") = a2;
    register uint32_t r_a7 __asm__("a7") = service;

    /* "memory": the monitor may write our buffers (mac's output), so the
     * compiler must not keep stale copies of memory in registers. */
    __asm__ volatile("ecall"
                     : "+r"(r_a0)
                     : "r"(r_a1), "r"(r_a2), "r"(r_a7)
                     : "memory");
    return r_a0;
}

int32_t tee_print(const void *buf, uint32_t len)
{
    return (int32_t)tee_ecall(TEE_SYS_PRINT, (uint32_t)(uintptr_t)buf, len, 0);
}

void tee_exit(uint32_t code)
{
    tee_ecall(TEE_SYS_EXIT, code, 0, 0);
    for (;;) {
        /* not reached */
    }
}

int32_t tee_mac(const void *msg, uint32_t len, uint8_t out[TEE_MAC_SIZE])
{
    return (int32_t)tee_ecall(TEE_SYS_MAC, (uint32_t)(uintptr_t)msg, len,
                              (uint32_t)(uintptr_t)out);
}

/* Called by compiler-generated code when a canary check fails. We cannot
 * trust anything on our stack any more, so we immediately hand control to
 * the monitor and tell it where the failed check is: the call instruction
 * just before our return address, inside the epilogue of the function
 * whose canary was overwritten. (The return address itself may already
 * point past that function, because this call never returns.) */
void __stack_chk_fail(void)
{
    uint32_t ra = (uint32_t)(uintptr_t)__builtin_return_address(0);

    tee_ecall(TEE_SYS_STACK_FAIL, ra - 4u, 0, 0);
    for (;;) {
        /* not reached: the monitor terminates the app */
    }
}

void tee_puts(const char *s)
{
    tee_print(s, strlen(s));
}

static const char tee_hex_digits[] = "0123456789abcdef";

void tee_put_hex32(uint32_t v)
{
    char text[10];
    int i;

    text[0] = '0';
    text[1] = 'x';
    for (i = 0; i < 8; i++) {
        text[2 + i] = tee_hex_digits[(v >> (28 - 4 * i)) & 0xFu];
    }
    tee_print(text, sizeof text);
}

void tee_put_dec(uint32_t v)
{
    char text[10];
    int n = sizeof text;

    do {
        text[--n] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    tee_print(&text[n], (uint32_t)(sizeof text - (unsigned)n));
}

void tee_put_hex_bytes(const uint8_t *p, uint32_t n)
{
    char text[64];
    uint32_t used = 0;
    uint32_t i;

    /* Format into a local buffer and print it in chunks: one ecall per
     * 32 bytes instead of one per byte. */
    for (i = 0; i < n; i++) {
        text[used++] = tee_hex_digits[p[i] >> 4];
        text[used++] = tee_hex_digits[p[i] & 0xFu];
        if (used == sizeof text) {
            tee_print(text, used);
            used = 0;
        }
    }
    if (used > 0) {
        tee_print(text, used);
    }
}
