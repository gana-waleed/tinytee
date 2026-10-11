/*
 * app_hog.c - an app that never gives the CPU back.
 *
 * Without preemption a single infinite loop would freeze the device. The
 * monitor armed the CLINT timer before starting us; when the budget runs
 * out the timer interrupt traps into M-mode (U-mode cannot mask M-level
 * interrupts) and the monitor terminates the app.
 */
#include <stdint.h>

#include "tee_api.h"

int main(void)
{
    volatile uint32_t spins = 0;

    tee_puts("[app_hog] entering an infinite loop...\n");
    for (;;) {
        spins++;
    }
}
