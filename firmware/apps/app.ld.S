/*
 * app.ld.S - linker script of an untrusted U-mode app.
 *
 * Code and read-only data go into the app's R-X region, writable data and
 * the stack into its RW- region (layout.h). The monitor's PMP entries 4
 * and 5 enforce exactly this split, so the app gets W^X for free: it can
 * never write to its code or execute its data.
 */
#include "layout.h"

OUTPUT_ARCH("riscv")
ENTRY(_start)

MEMORY
{
    APP_TEXT (rx) : ORIGIN = APP_TEXT_BASE, LENGTH = APP_TEXT_SIZE
    APP_DATA (rw) : ORIGIN = APP_DATA_BASE, LENGTH = APP_DATA_SIZE
}

SECTIONS
{
    .text : {
        KEEP(*(.text.start))        /* _start must sit at APP_TEXT_BASE */
        *(.text .text.*)
    } > APP_TEXT

    .rodata : {
        *(.rodata .rodata.* .srodata .srodata.*)
    } > APP_TEXT

    .data : {
        *(.data .data.* .sdata .sdata.*)
    } > APP_DATA

    .bss (NOLOAD) : {
        . = ALIGN(4);
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > APP_DATA

    __app_stack_top = ORIGIN(APP_DATA) + LENGTH(APP_DATA);
    ASSERT(__app_stack_top - __bss_end >= 0x2000, "app stack < 8 KiB")
}
