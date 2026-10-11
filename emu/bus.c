/*
 * bus.c - RAM and the three memory-mapped devices (UART, finisher, CLINT).
 */
#include "bus.h"

#include <stdio.h>
#include <stdlib.h>

/* Default UART sink: the host's standard output. */
static void tt_bus_stdout_putc(void *ctx, uint8_t ch)
{
    (void)ctx;
    putchar(ch);
}

bool tt_bus_init(tt_bus_t *bus)
{
    bus->ram = calloc(TT_RAM_SIZE, 1);
    if (bus->ram == NULL) {
        return false;
    }
    bus->ram_size = TT_RAM_SIZE;
    bus->putc = tt_bus_stdout_putc;
    bus->putc_ctx = NULL;
    bus->mtime = 0;
    /* All ones: "never" - no timer interrupt until software arms it. */
    bus->mtimecmp = UINT64_MAX;
    bus->halted = false;
    bus->exit_code = 0;
    bus->has_tohost = false;
    bus->tohost = 0;
    return true;
}

void tt_bus_free(tt_bus_t *bus)
{
    free(bus->ram);
    bus->ram = NULL;
}

/* Is the address inside the device window [base, base + size)?
 * Written as a subtraction so it cannot overflow: if addr < base the
 * unsigned difference wraps to a huge number and the test fails. */
static bool tt_in_window(uint32_t addr, uint32_t base, uint32_t size)
{
    return addr - base < size;
}

/* ---- RAM: little-endian, assembled byte by byte so the emulator gives
 * the same result on a big-endian host. ------------------------------- */

static uint32_t tt_ram_read(const uint8_t *p, unsigned size)
{
    uint32_t v = 0;
    unsigned i;

    for (i = 0; i < size; i++) {
        v |= (uint32_t)p[i] << (8u * i);
    }
    return v;
}

static void tt_ram_write(uint8_t *p, unsigned size, uint32_t v)
{
    unsigned i;

    for (i = 0; i < size; i++) {
        p[i] = (uint8_t)(v >> (8u * i));
    }
}

/* ---- tohost (riscv-tests) -------------------------------------------- */

/* riscv-tests end by storing to the 64-bit `tohost` word: 1 means pass,
 * (n << 1) | 1 means test case n failed. Even values would be system-call
 * requests from a proxy-kernel environment, which we do not support. */
static void tt_check_tohost(tt_bus_t *bus, uint32_t addr)
{
    uint32_t value;

    if (!bus->has_tohost || addr - bus->tohost >= 8u) {
        return;
    }
    if (!tt_bus_in_ram(bus, bus->tohost, 4)) {
        return;
    }
    value = tt_ram_read(tt_bus_ram_ptr(bus, bus->tohost), 4);
    if (value & 1u) {
        bus->halted = true;
        bus->exit_code = (int)(value >> 1);
    }
}

/* ---- Devices ------------------------------------------------------------ */

static bool tt_uart_load(uint32_t offset, uint32_t *value)
{
    /* Reading the line status says "ready to transmit"; we never make the
     * firmware wait. Every other register reads as zero. */
    *value = (offset == TT_UART_LSR) ? TT_UART_LSR_TX_IDLE : 0u;
    return true;
}

static bool tt_uart_store(tt_bus_t *bus, uint32_t offset, uint32_t value)
{
    if (offset == TT_UART_THR) {
        bus->putc(bus->putc_ctx, (uint8_t)value);
    }
    return true; /* writes to other registers are accepted and ignored */
}

static bool tt_finisher_store(tt_bus_t *bus, uint32_t offset,
                              unsigned size, uint32_t value)
{
    if (offset != 0 || size != 4) {
        return false;
    }
    if ((value & 0xFFFFu) == TT_FINISHER_PASS) {
        bus->halted = true;
        bus->exit_code = 0;
    } else if ((value & 0xFFFFu) == TT_FINISHER_FAIL) {
        bus->halted = true;
        bus->exit_code = (int)(value >> 16);
    }
    return true;
}

/* The CLINT's 64-bit registers are accessed as two aligned 32-bit words,
 * because an RV32 core cannot do a 64-bit load or store. */
static bool tt_clint_reg(tt_bus_t *bus, uint32_t offset, uint64_t **reg,
                         unsigned *shift)
{
    if (offset - TT_CLINT_MTIMECMP < 8u) {
        *reg = &bus->mtimecmp;
        *shift = 8u * (offset - TT_CLINT_MTIMECMP);
    } else if (offset - TT_CLINT_MTIME < 8u) {
        *reg = &bus->mtime;
        *shift = 8u * (offset - TT_CLINT_MTIME);
    } else {
        return false;
    }
    return *shift == 0 || *shift == 32;
}

static bool tt_clint_load(tt_bus_t *bus, uint32_t offset, unsigned size,
                          uint32_t *value)
{
    uint64_t *reg;
    unsigned shift;

    if (size != 4 || !tt_clint_reg(bus, offset, &reg, &shift)) {
        return false;
    }
    *value = (uint32_t)(*reg >> shift);
    return true;
}

static bool tt_clint_store(tt_bus_t *bus, uint32_t offset, unsigned size,
                           uint32_t value)
{
    uint64_t *reg;
    unsigned shift;

    if (size != 4 || !tt_clint_reg(bus, offset, &reg, &shift)) {
        return false;
    }
    *reg &= ~((uint64_t)0xFFFFFFFFu << shift);
    *reg |= (uint64_t)value << shift;
    return true;
}

/* ---- Public load/store: one address decoder ------------------------------ */

bool tt_bus_load(tt_bus_t *bus, uint32_t addr, unsigned size,
                 uint32_t *value)
{
    if (tt_bus_in_ram(bus, addr, size)) {
        *value = tt_ram_read(tt_bus_ram_ptr(bus, addr), size);
        return true;
    }
    if (tt_in_window(addr, TT_UART_BASE, TT_UART_SIZE)) {
        return tt_uart_load(addr - TT_UART_BASE, value);
    }
    if (tt_in_window(addr, TT_CLINT_BASE, TT_CLINT_SIZE)) {
        return tt_clint_load(bus, addr - TT_CLINT_BASE, size, value);
    }
    if (tt_in_window(addr, TT_FINISHER_BASE, TT_FINISHER_SIZE)) {
        *value = 0; /* the finisher is write-only; reads return 0 */
        return true;
    }
    return false; /* nothing mapped here: access fault */
}

bool tt_bus_store(tt_bus_t *bus, uint32_t addr, unsigned size,
                  uint32_t value)
{
    if (tt_bus_in_ram(bus, addr, size)) {
        tt_ram_write(tt_bus_ram_ptr(bus, addr), size, value);
        tt_check_tohost(bus, addr);
        return true;
    }
    if (tt_in_window(addr, TT_UART_BASE, TT_UART_SIZE)) {
        return tt_uart_store(bus, addr - TT_UART_BASE, value);
    }
    if (tt_in_window(addr, TT_CLINT_BASE, TT_CLINT_SIZE)) {
        return tt_clint_store(bus, addr - TT_CLINT_BASE, size, value);
    }
    if (tt_in_window(addr, TT_FINISHER_BASE, TT_FINISHER_SIZE)) {
        return tt_finisher_store(bus, addr - TT_FINISHER_BASE, size, value);
    }
    return false;
}
