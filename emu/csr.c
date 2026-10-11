/*
 * csr.c - CSR read/write with the privilege and read-only rules.
 */
#include "csr.h"

/* misa: RV32 (MXL = 1) with the I, M and U "extensions". Read-only here:
 * misa is WARL and we simply do not let software switch extensions off. */
#define TT_MISA_VALUE \
    (MISA_MXL_32 | MISA_EXT('I') | MISA_EXT('M') | MISA_EXT('U'))

/* mstatus bits software can change. Everything else reads as zero. */
#define TT_MSTATUS_WRITABLE (MSTATUS_MIE | MSTATUS_MPIE | MSTATUS_MPP | \
                             MSTATUS_TW)

/* Interrupt-enable bits that exist on this hart. */
#define TT_MIE_WRITABLE (MIP_MSIP | MIP_MTIP | MIP_MEIP)

/* Bits 9:8 of the CSR address: the lowest privilege that may access it. */
static unsigned tt_csr_min_priv(uint32_t addr)
{
    return (addr >> 8) & 3u;
}

/* Bits 11:10 == 0b11 mark a read-only CSR. */
static bool tt_csr_is_read_only(uint32_t addr)
{
    return ((addr >> 10) & 3u) == 3u;
}

/* User-level counter shadows (cycle, time, instret and their high halves)
 * are only readable from U-mode if M-mode set the matching mcounteren bit:
 * bit 0 for cycle, 1 for time, 2 for instret. A monitor clears these to
 * stop untrusted code from building precise timers for side channels. */
static bool tt_counter_allowed(const tt_cpu_t *cpu, uint32_t addr)
{
    unsigned bit = addr & 0x1Fu;

    return cpu->priv == PRIV_M || ((cpu->mcounteren >> bit) & 1u) != 0;
}

/* mstatus.MPP is WARL: only U (0) and M (3) exist on this hart, so the
 * reserved encodings for S and H modes are turned into U. */
static void tt_write_mstatus(tt_cpu_t *cpu, uint32_t value)
{
    uint32_t mpp = (value & MSTATUS_MPP) >> MSTATUS_MPP_SHIFT;

    if (mpp != PRIV_M) {
        value &= ~MSTATUS_MPP; /* PRIV_U */
    }
    cpu->mstatus = value & TT_MSTATUS_WRITABLE;
}

/* Replace the low or high 32 bits of a 64-bit counter. */
static void tt_write_half(uint64_t *counter, bool high, uint32_t value)
{
    if (high) {
        *counter = (*counter & 0xFFFFFFFFu) | ((uint64_t)value << 32);
    } else {
        *counter = (*counter & ~(uint64_t)0xFFFFFFFFu) | value;
    }
}

static bool tt_is_pmpcfg(uint32_t addr)
{
    return addr - CSR_PMPCFG0 < 4u;
}

static bool tt_is_pmpaddr(uint32_t addr)
{
    return addr - CSR_PMPADDR0 < TT_PMP_ENTRIES;
}

bool tt_csr_read(tt_cpu_t *cpu, uint32_t addr, uint32_t *value)
{
    if (tt_csr_min_priv(addr) > (unsigned)cpu->priv) {
        return false;
    }

    switch (addr) {
    case CSR_MSTATUS:    *value = cpu->mstatus; break;
    case CSR_MISA:       *value = TT_MISA_VALUE; break;
    case CSR_MIE:        *value = cpu->mie; break;
    case CSR_MTVEC:      *value = cpu->mtvec; break;
    case CSR_MCOUNTEREN: *value = cpu->mcounteren; break;
    case CSR_MSTATUSH:   *value = 0; break; /* little-endian M-mode only */
    case CSR_MCOUNTINHIBIT: *value = cpu->mcountinhibit; break;
    case CSR_MSCRATCH:   *value = cpu->mscratch; break;
    case CSR_MEPC:       *value = cpu->mepc; break;
    case CSR_MCAUSE:     *value = cpu->mcause; break;
    case CSR_MTVAL:      *value = cpu->mtval; break;
    case CSR_MIP:
        *value = tt_bus_timer_pending(cpu->bus) ? MIP_MTIP : 0u;
        break;

    /* No hardware breakpoints: the debug spec lets tselect/tdata read
     * as 0 to say "no triggers here", and writes are ignored. */
    case CSR_TSELECT:
    case CSR_TDATA1:
    case CSR_TDATA2:     *value = 0; break;

    case CSR_MCYCLE:     *value = (uint32_t)cpu->mcycle; break;
    case CSR_MCYCLEH:    *value = (uint32_t)(cpu->mcycle >> 32); break;
    case CSR_MINSTRET:   *value = (uint32_t)cpu->minstret; break;
    case CSR_MINSTRETH:  *value = (uint32_t)(cpu->minstret >> 32); break;

    case CSR_CYCLE:
    case CSR_CYCLEH:
    case CSR_TIME:
    case CSR_TIMEH:
    case CSR_INSTRET:
    case CSR_INSTRETH: {
        bool high = addr >= CSR_CYCLEH;
        uint64_t v;

        if (!tt_counter_allowed(cpu, addr)) {
            return false;
        }
        if ((addr & 0x1Fu) == 0u) {
            v = cpu->mcycle;
        } else if ((addr & 0x1Fu) == 1u) {
            v = cpu->bus->mtime; /* "time" is the CLINT's mtime */
        } else {
            v = cpu->minstret;
        }
        *value = high ? (uint32_t)(v >> 32) : (uint32_t)v;
        break;
    }

    /* Machine information registers: zero means "not implemented /
     * non-commercial", which the spec allows. */
    case CSR_MVENDORID:
    case CSR_MARCHID:
    case CSR_MIMPID:
    case CSR_MHARTID:
    case CSR_MCONFIGPTR: *value = 0; break;

    default:
        if (tt_is_pmpcfg(addr)) {
            *value = tt_pmp_read_cfg(&cpu->pmp, addr - CSR_PMPCFG0);
        } else if (tt_is_pmpaddr(addr)) {
            *value = tt_pmp_read_addr(&cpu->pmp, addr - CSR_PMPADDR0);
        } else {
            return false; /* not implemented: illegal instruction */
        }
        break;
    }
    return true;
}

bool tt_csr_write(tt_cpu_t *cpu, uint32_t addr, uint32_t value)
{
    if (tt_csr_min_priv(addr) > (unsigned)cpu->priv ||
        tt_csr_is_read_only(addr)) {
        return false;
    }

    switch (addr) {
    case CSR_MSTATUS:    tt_write_mstatus(cpu, value); break;
    case CSR_MISA:       break; /* WARL, fixed value */
    case CSR_MIE:        cpu->mie = value & TT_MIE_WRITABLE; break;
    /* mtvec: direct mode only, so MODE (bits 1:0) is forced to 0. */
    case CSR_MTVEC:      cpu->mtvec = value & ~3u; break;
    case CSR_MCOUNTEREN: cpu->mcounteren = value & 7u; break;
    case CSR_MSTATUSH:   break;
    /* mcountinhibit: bit 1 (time) does not exist, so it stays 0. */
    case CSR_MCOUNTINHIBIT: cpu->mcountinhibit = value & 5u; break;
    case CSR_MSCRATCH:   cpu->mscratch = value; break;
    /* mepc: without the C extension instructions are 4-byte aligned, so
     * bits 1:0 always read as zero (and mret can never jump misaligned). */
    case CSR_MEPC:       cpu->mepc = value & ~3u; break;
    case CSR_MCAUSE:     cpu->mcause = value; break;
    case CSR_MTVAL:      cpu->mtval = value; break;
    case CSR_MIP:        break; /* MTIP is driven by the CLINT, read-only */
    case CSR_TSELECT:
    case CSR_TDATA1:
    case CSR_TDATA2:     break;

    case CSR_MCYCLE:
    case CSR_MCYCLEH:
        tt_write_half(&cpu->mcycle, addr == CSR_MCYCLEH, value);
        cpu->cycle_written = true;
        break;
    case CSR_MINSTRET:
    case CSR_MINSTRETH:
        tt_write_half(&cpu->minstret, addr == CSR_MINSTRETH, value);
        cpu->instret_written = true;
        break;

    default:
        if (tt_is_pmpcfg(addr)) {
            tt_pmp_write_cfg(&cpu->pmp, addr - CSR_PMPCFG0, value);
        } else if (tt_is_pmpaddr(addr)) {
            tt_pmp_write_addr(&cpu->pmp, addr - CSR_PMPADDR0, value);
        } else {
            return false;
        }
        break;
    }
    return true;
}
