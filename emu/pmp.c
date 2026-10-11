/*
 * pmp.c - Physical Memory Protection checks and CSR rules.
 *
 * Spec rules implemented here (privileged spec 20211203, section 3.7.1):
 *  1. Entries are checked in order 0..15; the LOWEST-numbered entry that
 *     matches any byte of the access decides. Later entries are ignored.
 *  2. That entry must cover ALL bytes of the access, otherwise the access
 *     fails - whatever the permission bits say, even in M-mode.
 *  3. M-mode accesses succeed if the matching entry is unlocked (L=0);
 *     locked entries are enforced on M-mode too.
 *  4. No entry matches: M-mode succeeds; U-mode FAILS, because this hart
 *     implements PMP entries. So once you have PMP, user code can only
 *     touch memory that M-mode explicitly granted - default deny.
 *  5. A locked entry ignores writes to its pmpcfg byte and its pmpaddr.
 *     If entry i+1 is a locked TOR entry, pmpaddr[i] is ignored too,
 *     because it is the bottom of that locked range.
 */
#include "pmp.h"

static unsigned tt_pmp_mode(uint8_t cfg)
{
    return (cfg & PMP_A_MASK) >> PMP_A_SHIFT;
}

bool tt_pmp_entry_range(const tt_pmp_t *pmp, unsigned i,
                        uint64_t *lo, uint64_t *hi)
{
    /* pmpaddr stores address bits 33:2, so shift left by 2 for bytes. */
    uint64_t raw = pmp->addr[i];

    switch (tt_pmp_mode(pmp->cfg[i])) {
    case PMP_A_TOR:
        /* Top Of Range: the previous entry's pmpaddr is the bottom (entry
         * 0 uses address 0). Its own A field does not matter. */
        *lo = (i == 0) ? 0 : (uint64_t)pmp->addr[i - 1] << 2;
        *hi = raw << 2;
        return *lo < *hi; /* bottom >= top: matches nothing */

    case PMP_A_NA4:
        *lo = raw << 2;
        *hi = *lo + 4u;
        return true;

    case PMP_A_NAPOT: {
        /* The number of trailing 1 bits, t, encodes the size: 2^(t+3)
         * bytes. Example: pmpaddr = 0x2000_0FFF has t = 12 trailing ones,
         * so the region is 2^15 = 32 KiB at base 0x2000_0000 << 2 =
         * 0x8000_0000.
         *
         * raw ^ (raw + 1) sets exactly bits 0..t (the trailing ones plus
         * the first zero above them). Clearing those bits leaves the base;
         * the mask plus one is the size in 4-byte units. */
        uint64_t ones = raw ^ (raw + 1u);
        *lo = (raw & ~ones) << 2;
        *hi = *lo + ((ones + 1u) << 2);
        return true;
    }

    default: /* PMP_A_OFF */
        return false;
    }
}

/* Refresh the decoded [lo, hi) table after any PMP CSR write. All entries
 * are refreshed because a TOR entry depends on its neighbour's pmpaddr. */
static void tt_pmp_recompute(tt_pmp_t *pmp)
{
    unsigned i;

    pmp->active = 0;
    for (i = 0; i < TT_PMP_ENTRIES; i++) {
        if (tt_pmp_entry_range(pmp, i, &pmp->lo[i], &pmp->hi[i])) {
            pmp->active = i + 1u;
        } else {
            pmp->lo[i] = 0;
            pmp->hi[i] = 0; /* empty range: never matches */
        }
    }
}

void tt_pmp_reset(tt_pmp_t *pmp)
{
    unsigned i;

    for (i = 0; i < TT_PMP_ENTRIES; i++) {
        pmp->cfg[i] = 0;
        pmp->addr[i] = 0;
    }
    tt_pmp_recompute(pmp);
}

bool tt_pmp_check(const tt_pmp_t *pmp, uint32_t addr, uint32_t size,
                  uint8_t perm, tt_priv_t priv)
{
    uint64_t start = addr;
    uint64_t end = start + size; /* 64-bit: cannot overflow */
    unsigned i;

    for (i = 0; i < pmp->active; i++) {
        uint64_t lo = pmp->lo[i];
        uint64_t hi = pmp->hi[i];
        uint8_t cfg = pmp->cfg[i];

        if (end <= lo || start >= hi) {
            continue; /* no byte of the access is in this entry (rule 1) */
        }
        if (start < lo || end > hi) {
            return false; /* only some bytes match: always fails (rule 2) */
        }
        if (priv == PRIV_M && !(cfg & PMP_L)) {
            return true; /* M-mode ignores unlocked entries (rule 3) */
        }
        return (cfg & perm) != 0;
    }
    return priv == PRIV_M; /* default: allow M, deny U (rule 4) */
}

/* ---- CSR interface ------------------------------------------------------ */

/* WARL ("write any, read legal") clean-up of a configuration byte:
 * bits 6:5 are reserved and read as zero, and the combination W=1, R=0 is
 * reserved by the spec, so we drop W (write-only memory makes no sense). */
static uint8_t tt_pmp_legalize_cfg(uint8_t v)
{
    v &= (uint8_t)(PMP_L | PMP_A_MASK | PMP_X | PMP_W | PMP_R);
    if ((v & PMP_W) && !(v & PMP_R)) {
        v &= (uint8_t)~PMP_W;
    }
    return v;
}

/* pmpcfgN packs the configuration bytes of entries 4N .. 4N+3, entry 4N
 * in the least significant byte (RV32 layout). */
uint32_t tt_pmp_read_cfg(const tt_pmp_t *pmp, unsigned index)
{
    uint32_t v = 0;
    unsigned b;

    for (b = 0; b < 4; b++) {
        v |= (uint32_t)pmp->cfg[4u * index + b] << (8u * b);
    }
    return v;
}

void tt_pmp_write_cfg(tt_pmp_t *pmp, unsigned index, uint32_t value)
{
    unsigned b;

    for (b = 0; b < 4; b++) {
        uint8_t *cfg = &pmp->cfg[4u * index + b];

        if (*cfg & PMP_L) {
            continue; /* locked: this byte keeps its value (rule 5) */
        }
        *cfg = tt_pmp_legalize_cfg((uint8_t)(value >> (8u * b)));
    }
    tt_pmp_recompute(pmp);
}

uint32_t tt_pmp_read_addr(const tt_pmp_t *pmp, unsigned index)
{
    return pmp->addr[index];
}

void tt_pmp_write_addr(tt_pmp_t *pmp, unsigned index, uint32_t value)
{
    if (pmp->cfg[index] & PMP_L) {
        return; /* locked entry (rule 5) */
    }
    if (index + 1u < TT_PMP_ENTRIES && (pmp->cfg[index + 1u] & PMP_L) &&
        tt_pmp_mode(pmp->cfg[index + 1u]) == PMP_A_TOR) {
        return; /* this register is the base of a locked TOR range */
    }
    pmp->addr[index] = value;
    tt_pmp_recompute(pmp);
}
