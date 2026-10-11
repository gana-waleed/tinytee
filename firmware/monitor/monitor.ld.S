/*
 * monitor.ld.S - linker script of the TEE image (monitor + vault + app).
 *
 * Run through the C preprocessor first (see the Makefile) so that the
 * addresses come from layout.h, the same header the C code uses.
 *
 * The finished ELF has one loadable segment per region. The untrusted app
 * is carried inside it as an opaque binary blob (.app_image, produced by
 * app_image.S with .incbin), the way a real secure-boot image carries the
 * non-secure firmware.
 */
#include "layout.h"

OUTPUT_ARCH("riscv")
ENTRY(_start)

MEMORY
{
    MON_TEXT (rx)  : ORIGIN = MON_TEXT_BASE, LENGTH = MON_TEXT_SIZE
    MON_DATA (rw)  : ORIGIN = MON_DATA_BASE, LENGTH = MON_DATA_SIZE
    VAULT    (r)   : ORIGIN = VAULT_BASE,    LENGTH = VAULT_SIZE
    APP      (rwx) : ORIGIN = APP_TEXT_BASE, LENGTH = APP_END - APP_TEXT_BASE
}

SECTIONS
{
    .text : {
        KEEP(*(.text.boot))         /* _start first: it is the reset vector */
        *(.text .text.*)
    } > MON_TEXT

    .rodata : {
        *(.rodata .rodata.* .srodata .srodata.*)
    } > MON_TEXT

    .data : {
        *(.data .data.* .sdata .sdata.*)
    } > MON_DATA

    .bss (NOLOAD) : {
        . = ALIGN(4);
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > MON_DATA

    /* The stack grows down from the end of the monitor data region. */
    __mon_stack_top = ORIGIN(MON_DATA) + LENGTH(MON_DATA);
    ASSERT(__mon_stack_top - __bss_end >= 0x2000, "monitor stack < 8 KiB")

    .vault : {
        KEEP(*(.vault))
    } > VAULT

    .app_image : {
        KEEP(*(.app_image))
    } > APP
}
