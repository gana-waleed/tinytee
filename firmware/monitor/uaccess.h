/*
 * uaccess.h - may the app legitimately hand this buffer to the monitor?
 *
 * The monitor runs in M-mode, where PMP does not restrict it (its entries
 * are unlocked), so it can read the key vault and write its own stack.
 * If it blindly used a pointer supplied by the app, the app could make the
 * monitor read or write memory the app itself is forbidden to touch: the
 * "confused deputy" bug, the most common TEE vulnerability class.
 *
 * Rule: before touching an app buffer, check that the APP ITSELF could
 * make that access - i.e. mirror the PMP grants the monitor gave it.
 *
 * Pure C99 with no RV32 dependencies, so the host unit tests compile and
 * test this exact file.
 */
#ifndef TT_UACCESS_H
#define TT_UACCESS_H

#include <stdbool.h>
#include <stdint.h>

/* Is [addr, addr + len) entirely inside [base, base + size)?
 * Never computes addr + len, which can wrap around 2^32. */
bool tee_range_within(uint32_t addr, uint32_t len,
                      uint32_t base, uint32_t size);

/* The app may read its code/rodata and its data/stack (PMP entries 4, 5). */
bool tee_app_can_read(uint32_t addr, uint32_t len);

/* The app may write only its data/stack region (PMP entry 5). In
 * particular the monitor must not write into the app's code on its
 * behalf: that would let the app bypass its own W^X protection. */
bool tee_app_can_write(uint32_t addr, uint32_t len);

#endif /* TT_UACCESS_H */
