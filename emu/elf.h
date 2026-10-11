/*
 * elf.h - a small, defensive ELF32 loader for RISC-V executables.
 *
 * An ELF file is untrusted input: every offset, size and count in it may
 * be a lie. The loader therefore checks each one against the real file
 * size and the real RAM before using it, validates EVERYTHING before
 * copying ANYTHING, and reports what was wrong instead of crashing.
 */
#ifndef TT_ELF_H
#define TT_ELF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bus.h"

typedef enum {
    TT_ELF_OK = 0,
    TT_ELF_TOO_SMALL,          /* shorter than an ELF header */
    TT_ELF_BAD_MAGIC,          /* does not start with 0x7F 'E' 'L' 'F' */
    TT_ELF_NOT_32BIT,          /* EI_CLASS is not ELFCLASS32 */
    TT_ELF_NOT_LITTLE_ENDIAN,  /* EI_DATA is not ELFDATA2LSB */
    TT_ELF_BAD_VERSION,        /* EI_VERSION / e_version is not 1 */
    TT_ELF_NOT_EXECUTABLE,     /* e_type is not ET_EXEC */
    TT_ELF_NOT_RISCV,          /* e_machine is not EM_RISCV */
    TT_ELF_BAD_PHDR_TABLE,     /* program header table malformed */
    TT_ELF_NO_LOAD_SEGMENTS,   /* nothing to load */
    TT_ELF_SEGMENT_OUT_OF_FILE,/* segment data extends past end of file */
    TT_ELF_SEGMENT_OUT_OF_RAM, /* segment would be placed outside RAM */
    TT_ELF_FILESZ_GT_MEMSZ,    /* more file bytes than memory bytes */
    TT_ELF_BAD_ENTRY,          /* entry point not in RAM or misaligned */
    TT_ELF_BAD_SHDR_TABLE,     /* section header table malformed */
    TT_ELF_BAD_SYMTAB          /* symbol / string table malformed */
} tt_elf_status_t;

typedef struct {
    uint32_t entry;            /* e_entry: where the CPU starts */
    unsigned load_segments;    /* number of PT_LOAD segments copied */
    bool has_tohost;           /* the file defines a `tohost` symbol */
    uint32_t tohost;
} tt_elf_info_t;

/* Validate the ELF image (size bytes at image) and, only if it is fully
 * valid, copy its PT_LOAD segments into RAM. On failure RAM is untouched. */
tt_elf_status_t tt_elf_load(const uint8_t *image, size_t size, tt_bus_t *bus,
                            tt_elf_info_t *info);

const char *tt_elf_strerror(tt_elf_status_t status);

#endif /* TT_ELF_H */
