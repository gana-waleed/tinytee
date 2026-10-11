/*
 * bus.h - the system bus: routes physical addresses to RAM or a device.
 *
 * The bus knows nothing about privilege or PMP. The CPU checks permissions
 * first (pmp.c) and only then asks the bus to move the data, just as a
 * real core's PMP unit sits between the pipeline and the interconnect.
 */
#ifndef TT_BUS_H
#define TT_BUS_H

#include <stdbool.h>
#include <stdint.h>

#include "platform.h"

/* Where UART output goes. The CLI prints to stdout; the tests capture it
 * into a buffer so they can check what the firmware printed. */
typedef void (*tt_putc_fn)(void *ctx, uint8_t ch);

typedef struct {
    uint8_t *ram;          /* TT_RAM_SIZE bytes at TT_RAM_BASE */
    uint32_t ram_size;

    tt_putc_fn putc;       /* UART sink */
    void *putc_ctx;

    uint64_t mtime;        /* CLINT: free-running timer */
    uint64_t mtimecmp;     /* CLINT: timer interrupt when mtime >= this */

    bool halted;           /* set by the finisher or by tohost */
    int exit_code;

    /* riscv-tests "tohost" convention: a store of an odd value v to this
     * address ends the run with exit code v >> 1 (0 means PASS). */
    bool has_tohost;
    uint32_t tohost;
} tt_bus_t;

/* Allocate zeroed RAM and reset the devices. Returns false on OOM. */
bool tt_bus_init(tt_bus_t *bus);
void tt_bus_free(tt_bus_t *bus);

/* Load / store `size` bytes (1, 2 or 4), little-endian. Return false if no
 * device answers at that address (the CPU turns that into an access
 * fault). Alignment is the CPU's job: it is checked before we get here. */
bool tt_bus_load(tt_bus_t *bus, uint32_t addr, unsigned size,
                 uint32_t *value);
bool tt_bus_store(tt_bus_t *bus, uint32_t addr, unsigned size,
                  uint32_t value);

/* The small helpers below run on every instruction, so they are defined
 * here as static inline functions: the compiler can then fold them into
 * the CPU's main loop instead of making a function call each time. */

/* True if [addr, addr + len) lies entirely inside RAM. Overflow-safe:
 * if addr < TT_RAM_BASE the unsigned subtraction wraps to a huge offset
 * and the first test fails; we never compute addr + len. */
static inline bool tt_bus_in_ram(const tt_bus_t *bus, uint32_t addr,
                                 uint32_t len)
{
    uint32_t offset = addr - TT_RAM_BASE;

    return offset < bus->ram_size && len <= bus->ram_size - offset;
}

/* Pointer to the RAM byte at a physical address already checked with
 * tt_bus_in_ram(). */
static inline uint8_t *tt_bus_ram_ptr(tt_bus_t *bus, uint32_t addr)
{
    return &bus->ram[addr - TT_RAM_BASE];
}

/* Read a little-endian 32-bit word from RAM already checked with
 * tt_bus_in_ram() (the instruction-fetch fast path). Assembled from
 * bytes, so the result does not depend on the host's endianness. */
static inline uint32_t tt_bus_ram_read32(const tt_bus_t *bus, uint32_t addr)
{
    const uint8_t *p = &bus->ram[addr - TT_RAM_BASE];

    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Advance the CLINT timer by one tick (called once per instruction). */
static inline void tt_bus_tick(tt_bus_t *bus)
{
    bus->mtime++;
}

/* True while the CLINT asserts its timer interrupt line (MTIP). */
static inline bool tt_bus_timer_pending(const tt_bus_t *bus)
{
    return bus->mtime >= bus->mtimecmp;
}

#endif /* TT_BUS_H */
