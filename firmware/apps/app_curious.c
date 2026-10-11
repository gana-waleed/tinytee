/*
 * app_curious.c - an app that tries to reach what it must not.
 *
 * Each build of this file (-DATTACK=n) makes one forbidden access. The
 * first one is enough: the hardware raises an exception, the monitor
 * reports it and terminates the app, so the line after the attack should
 * never print.
 *
 *   1  read the key vault                  -> load access fault
 *   2  read the monitor's stack            -> load access fault
 *   3  overwrite the monitor's code        -> store access fault
 *   4  write the UART directly             -> store access fault
 *   5  execute code written to app data    -> instruction access fault
 *   6  rewrite PMP to switch it off        -> illegal instruction
 */
#include <stdint.h>

#include "layout.h"
#include "platform.h"
#include "tee_api.h"

#ifndef ATTACK
#define ATTACK 1
#endif

static uint32_t code_buffer[1]; /* app data: writable, NOT executable */

static uint32_t attack(void)
{
    switch (ATTACK) {
    case 1:
        tee_puts("[app_curious] reading the key vault directly at ");
        tee_put_hex32(VAULT_BASE);
        tee_puts("...\n");
        return *(volatile const uint32_t *)VAULT_BASE;
    case 2:
        tee_puts("[app_curious] reading the monitor's stack...\n");
        return *(volatile const uint32_t *)(MON_DATA_BASE + MON_DATA_SIZE - 16);
    case 3:
        /* Reading monitor code is allowed (see the PMP trade-off notes in
         * monitor.c) - code is not secret. Writing it is not. */
        tee_puts("[app_curious] monitor code is readable (not secret): "
                 "first word = ");
        tee_put_hex32(*(volatile const uint32_t *)MON_TEXT_BASE);
        tee_puts("\n[app_curious] now patching the monitor's code...\n");
        *(volatile uint32_t *)MON_TEXT_BASE = 0x00000013u; /* nop */
        return 0;
    case 4:
        tee_puts("[app_curious] writing to the UART directly, bypassing "
                 "the monitor...\n");
        *(volatile uint8_t *)(TT_UART_BASE + TT_UART_THR) = '!';
        return 0;
    case 5: {
        void (*injected)(void);

        tee_puts("[app_curious] writing a 'ret' instruction into app data "
                 "and jumping to it...\n");
        code_buffer[0] = 0x00008067u; /* ret */
        injected = (void (*)(void))(uintptr_t)code_buffer;
        injected();
        return 0;
    }
    default:
        tee_puts("[app_curious] trying to switch PMP off (csrw pmpcfg0, "
                 "zero)...\n");
        __asm__ volatile("csrw pmpcfg0, zero");
        return 0;
    }
}

int main(void)
{
    uint32_t value = attack();

    tee_puts("[app_curious] the attack WORKED, got ");
    tee_put_hex32(value);
    tee_puts(" - isolation is broken!\n");
    return 1;
}
