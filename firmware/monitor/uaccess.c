/*
 * uaccess.c - validation of buffers passed by the app to the monitor.
 */
#include "uaccess.h"

#include "layout.h"

bool tee_range_within(uint32_t addr, uint32_t len,
                      uint32_t base, uint32_t size)
{
    uint32_t offset;

    if (addr < base) {
        return false;
    }
    offset = addr - base;
    if (offset > size) {
        return false;
    }
    /* The tempting check "addr + len <= base + size" is WRONG: with
     * addr = 0x80018000 and len = 0xFFFFF000 the sum wraps to 0x80017000,
     * which passes, and the monitor would then read through the whole
     * address space - key vault included. Comparing the length with the
     * space that is left cannot overflow. */
    return len <= size - offset;
}

bool tee_app_can_read(uint32_t addr, uint32_t len)
{
    return tee_range_within(addr, len, APP_TEXT_BASE,
                            APP_END - APP_TEXT_BASE);
}

bool tee_app_can_write(uint32_t addr, uint32_t len)
{
    return tee_range_within(addr, len, APP_DATA_BASE, APP_DATA_SIZE);
}
