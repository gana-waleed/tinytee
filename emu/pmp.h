/*
 * pmp.h - RISC-V Physical Memory Protection (privileged spec, section 3.7).
 *
 * PMP is the hardware feature that makes the TEE possible. Machine-mode
 * software programs up to 16 entries; each one describes an address range
 * and the permissions (read / write / execute) that lower-privileged code
 * gets there. The core checks every instruction fetch, load and store
 * against the entries before the access reaches the bus.
 *
 * Each entry has an 8-bit configuration byte:
 *
 *     7     6   5   4   3    2   1   0
 *   | L | 0 | 0 |   A   | X | W | R |
 *
 *   R, W, X  permissions
 *   A        address-matching mode: OFF, TOR, NA4 or NAPOT
 *   L        lock: the entry can no longer be changed (until reset) and
 *            its permissions now also apply to M-mode
 *
 * and a 32-bit pmpaddr register holding bits 33:2 of an address.
 */
#ifndef TT_PMP_H
#define TT_PMP_H

#include <stdbool.h>
#include <stdint.h>

#include "riscv.h"

#define TT_PMP_ENTRIES 16

/* Configuration byte fields. */
#define PMP_R        0x01u
#define PMP_W        0x02u
#define PMP_X        0x04u
#define PMP_A_SHIFT  3
#define PMP_A_MASK   (3u << PMP_A_SHIFT)
#define PMP_L        0x80u

/* Address-matching modes (the A field). */
#define PMP_A_OFF    0u /* entry disabled */
#define PMP_A_TOR    1u /* top of range: pmpaddr[i-1] <= a < pmpaddr[i] */
#define PMP_A_NA4    2u /* naturally aligned 4-byte region */
#define PMP_A_NAPOT  3u /* naturally aligned power-of-two region, >= 8 B */

typedef struct {
    uint8_t  cfg[TT_PMP_ENTRIES];   /* architectural pmpNcfg bytes */
    uint32_t addr[TT_PMP_ENTRIES];  /* architectural pmpaddrN registers */

    /* Decoded byte range [lo, hi) of each entry, recomputed whenever a
     * pmpcfg or pmpaddr register changes, so the per-access check is just
     * two comparisons. 64-bit because a PMP region can reach 2^34 (pmpaddr
     * holds address bits 33:2) and "end" must not overflow. */
    uint64_t lo[TT_PMP_ENTRIES];
    uint64_t hi[TT_PMP_ENTRIES];

    /* 1 + the highest index of an entry that can match (0: none). The
     * check loop stops there instead of scanning 16 mostly-OFF entries. */
    unsigned active;
} tt_pmp_t;

/* All entries OFF and unlocked (the reset state). */
void tt_pmp_reset(tt_pmp_t *pmp);

/* Is an access of `size` bytes at `addr`, needing permission `perm`
 * (PMP_R, PMP_W or PMP_X), allowed for code running at privilege `priv`? */
bool tt_pmp_check(const tt_pmp_t *pmp, uint32_t addr, uint32_t size,
                  uint8_t perm, tt_priv_t priv);

/* CSR interface. `index` is 0..3 for pmpcfgN and 0..15 for pmpaddrN.
 * Writes obey the lock rules; illegal values are legalised (WARL). */
uint32_t tt_pmp_read_cfg(const tt_pmp_t *pmp, unsigned index);
void     tt_pmp_write_cfg(tt_pmp_t *pmp, unsigned index, uint32_t value);
uint32_t tt_pmp_read_addr(const tt_pmp_t *pmp, unsigned index);
void     tt_pmp_write_addr(tt_pmp_t *pmp, unsigned index, uint32_t value);

/* Decode one entry's byte range. Returns false if the entry matches
 * nothing (mode OFF, or an empty TOR range). Exposed for the unit tests
 * and for the --trace dump. */
bool tt_pmp_entry_range(const tt_pmp_t *pmp, unsigned i,
                        uint64_t *lo, uint64_t *hi);

#endif /* TT_PMP_H */
