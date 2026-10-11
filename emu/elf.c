/*
 * elf.c - ELF32 loader written from the System V ABI / ELF specification.
 *
 * Design rules (each one closes a classic loader bug):
 *  - Fields are read byte by byte with explicit little-endian helpers.
 *    We never cast the buffer to a struct pointer, so there is no
 *    misaligned access, no struct-padding surprise and no host-endian
 *    dependence.
 *  - Every "offset + size" check is done in 64-bit arithmetic (or written
 *    as "size <= limit - offset"), so a huge value cannot wrap around and
 *    pass the check.
 *  - Two passes: validate all program headers first, copy second. A file
 *    rejected half-way never leaves a half-loaded memory image.
 */
#include "elf.h"

#include <string.h>

/* ---- ELF constants (only those we use) --------------------------------- */
#define EI_NIDENT      16
#define ELFCLASS32     1
#define ELFDATA2LSB    1
#define EV_CURRENT     1
#define ET_EXEC        2
#define EM_RISCV       243
#define PT_LOAD        1
#define SHT_SYMTAB     2

#define ELF32_EHDR_SIZE 52u
#define ELF32_PHDR_SIZE 32u
#define ELF32_SHDR_SIZE 40u
#define ELF32_SYM_SIZE  16u

/* A sane upper bound: real firmware has a handful of segments. Bounding
 * the loop also bounds the work an adversarial file can make us do. */
#define TT_ELF_MAX_PHDRS 64u

typedef struct {
    const uint8_t *data;
    size_t size;
} tt_elf_file_t;

static uint32_t tt_rd16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t tt_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Is [offset, offset + len) inside the file? 64-bit: cannot overflow. */
static bool tt_in_file(const tt_elf_file_t *f, uint64_t offset, uint64_t len)
{
    return offset <= f->size && len <= f->size - offset;
}

/* ---- ELF header ------------------------------------------------------- */

static tt_elf_status_t tt_check_ehdr(const tt_elf_file_t *f)
{
    const uint8_t *h = f->data;

    if (f->size < ELF32_EHDR_SIZE) {
        return TT_ELF_TOO_SMALL;
    }
    if (h[0] != 0x7F || h[1] != 'E' || h[2] != 'L' || h[3] != 'F') {
        return TT_ELF_BAD_MAGIC;
    }
    if (h[4] != ELFCLASS32) {
        return TT_ELF_NOT_32BIT;
    }
    if (h[5] != ELFDATA2LSB) {
        return TT_ELF_NOT_LITTLE_ENDIAN;
    }
    if (h[6] != EV_CURRENT || tt_rd32(h + 20) != EV_CURRENT) {
        return TT_ELF_BAD_VERSION;
    }
    if (tt_rd16(h + 16) != ET_EXEC) {
        return TT_ELF_NOT_EXECUTABLE;
    }
    if (tt_rd16(h + 18) != EM_RISCV) {
        return TT_ELF_NOT_RISCV;
    }
    return TT_ELF_OK;
}

/* ---- Program headers -------------------------------------------------- */

typedef struct {
    uint32_t type, offset, paddr, filesz, memsz;
} tt_phdr_t;

static void tt_read_phdr(const tt_elf_file_t *f, uint32_t index, tt_phdr_t *ph)
{
    const uint8_t *p = f->data + tt_rd32(f->data + 28) +
                       (size_t)index * ELF32_PHDR_SIZE;

    ph->type = tt_rd32(p + 0);
    ph->offset = tt_rd32(p + 4);
    /* p + 8 is p_vaddr. Without an MMU the physical address (p_paddr) is
     * where the bytes must go, so that is the one we use. */
    ph->paddr = tt_rd32(p + 12);
    ph->filesz = tt_rd32(p + 16);
    ph->memsz = tt_rd32(p + 20);
}

static tt_elf_status_t tt_check_phdr_table(const tt_elf_file_t *f)
{
    uint32_t phoff = tt_rd32(f->data + 28);
    uint32_t phentsize = tt_rd16(f->data + 42);
    uint32_t phnum = tt_rd16(f->data + 44);

    if (phentsize != ELF32_PHDR_SIZE || phnum == 0 ||
        phnum > TT_ELF_MAX_PHDRS ||
        !tt_in_file(f, phoff, (uint64_t)phnum * ELF32_PHDR_SIZE)) {
        return TT_ELF_BAD_PHDR_TABLE;
    }
    return TT_ELF_OK;
}

static tt_elf_status_t tt_check_segment(const tt_elf_file_t *f,
                                        const tt_bus_t *bus,
                                        const tt_phdr_t *ph)
{
    if (ph->filesz > ph->memsz) {
        return TT_ELF_FILESZ_GT_MEMSZ;
    }
    if (!tt_in_file(f, ph->offset, ph->filesz)) {
        return TT_ELF_SEGMENT_OUT_OF_FILE;
    }
    if (!tt_bus_in_ram(bus, ph->paddr, ph->memsz)) {
        return TT_ELF_SEGMENT_OUT_OF_RAM;
    }
    return TT_ELF_OK;
}

/* Pass 1: validate every PT_LOAD segment, count them. */
static tt_elf_status_t tt_check_segments(const tt_elf_file_t *f,
                                         const tt_bus_t *bus,
                                         unsigned *count)
{
    uint32_t phnum = tt_rd16(f->data + 44);
    uint32_t i;

    *count = 0;
    for (i = 0; i < phnum; i++) {
        tt_phdr_t ph;
        tt_elf_status_t st;

        tt_read_phdr(f, i, &ph);
        if (ph.type != PT_LOAD || ph.memsz == 0) {
            continue; /* notes, attributes, empty segments: ignored */
        }
        st = tt_check_segment(f, bus, &ph);
        if (st != TT_ELF_OK) {
            return st;
        }
        (*count)++;
    }
    return (*count == 0) ? TT_ELF_NO_LOAD_SEGMENTS : TT_ELF_OK;
}

/* Pass 2: copy file bytes and zero the rest (.bss). Only called after
 * pass 1 accepted every segment, so no check can fail here. */
static void tt_copy_segments(const tt_elf_file_t *f, tt_bus_t *bus)
{
    uint32_t phnum = tt_rd16(f->data + 44);
    uint32_t i;

    for (i = 0; i < phnum; i++) {
        tt_phdr_t ph;
        uint8_t *dst;

        tt_read_phdr(f, i, &ph);
        if (ph.type != PT_LOAD || ph.memsz == 0) {
            continue;
        }
        dst = tt_bus_ram_ptr(bus, ph.paddr);
        memcpy(dst, f->data + ph.offset, ph.filesz);
        memset(dst + ph.filesz, 0, ph.memsz - ph.filesz);
    }
}

/* ---- Optional symbol table: find `tohost` ------------------------------
 * Only riscv-tests need this. The section header table is optional in an
 * executable, but if it is present it must be well formed. */

typedef struct {
    uint32_t type, offset, size, link, entsize;
} tt_shdr_t;

static void tt_read_shdr(const tt_elf_file_t *f, uint32_t index, tt_shdr_t *sh)
{
    const uint8_t *p = f->data + tt_rd32(f->data + 32) +
                       (size_t)index * ELF32_SHDR_SIZE;

    sh->type = tt_rd32(p + 4);
    sh->offset = tt_rd32(p + 16);
    sh->size = tt_rd32(p + 20);
    sh->link = tt_rd32(p + 24);
    sh->entsize = tt_rd32(p + 36);
}

/* Does the NUL-terminated name at strtab[name] equal `want`? Never reads
 * past the end of the string table, even if the name is unterminated. */
static bool tt_name_equals(const tt_elf_file_t *f, const tt_shdr_t *strtab,
                           uint32_t name, const char *want)
{
    size_t len = strlen(want) + 1u; /* include the terminating NUL */

    if (name >= strtab->size || len > strtab->size - name) {
        return false;
    }
    return memcmp(f->data + strtab->offset + name, want, len) == 0;
}

static tt_elf_status_t tt_scan_symtab(const tt_elf_file_t *f,
                                      const tt_shdr_t *symtab,
                                      const tt_shdr_t *strtab,
                                      tt_elf_info_t *info)
{
    uint32_t count, i;

    if (symtab->entsize != ELF32_SYM_SIZE ||
        !tt_in_file(f, symtab->offset, symtab->size) ||
        !tt_in_file(f, strtab->offset, strtab->size)) {
        return TT_ELF_BAD_SYMTAB;
    }
    count = symtab->size / ELF32_SYM_SIZE;
    for (i = 0; i < count; i++) {
        const uint8_t *sym = f->data + symtab->offset +
                             (size_t)i * ELF32_SYM_SIZE;

        if (tt_name_equals(f, strtab, tt_rd32(sym + 0), "tohost")) {
            info->has_tohost = true;
            info->tohost = tt_rd32(sym + 4);
            break;
        }
    }
    return TT_ELF_OK;
}

static tt_elf_status_t tt_find_tohost(const tt_elf_file_t *f,
                                      tt_elf_info_t *info)
{
    uint32_t shoff = tt_rd32(f->data + 32);
    uint32_t shentsize = tt_rd16(f->data + 46);
    uint32_t shnum = tt_rd16(f->data + 48);
    uint32_t i;

    if (shoff == 0 || shnum == 0) {
        return TT_ELF_OK; /* no section headers: nothing to look up */
    }
    if (shentsize != ELF32_SHDR_SIZE ||
        !tt_in_file(f, shoff, (uint64_t)shnum * ELF32_SHDR_SIZE)) {
        return TT_ELF_BAD_SHDR_TABLE;
    }
    for (i = 0; i < shnum; i++) {
        tt_shdr_t symtab, strtab;

        tt_read_shdr(f, i, &symtab);
        if (symtab.type != SHT_SYMTAB) {
            continue;
        }
        /* sh_link of a symbol table names its string table section. */
        if (symtab.link >= shnum) {
            return TT_ELF_BAD_SYMTAB;
        }
        tt_read_shdr(f, symtab.link, &strtab);
        return tt_scan_symtab(f, &symtab, &strtab, info);
    }
    return TT_ELF_OK;
}

/* ---- Public entry point ------------------------------------------------- */

tt_elf_status_t tt_elf_load(const uint8_t *image, size_t size, tt_bus_t *bus,
                            tt_elf_info_t *info)
{
    tt_elf_file_t f;
    tt_elf_status_t st;
    unsigned count;

    f.data = image;
    f.size = size;
    info->entry = 0;
    info->load_segments = 0;
    info->has_tohost = false;
    info->tohost = 0;

    if ((st = tt_check_ehdr(&f)) != TT_ELF_OK ||
        (st = tt_check_phdr_table(&f)) != TT_ELF_OK ||
        (st = tt_check_segments(&f, bus, &count)) != TT_ELF_OK ||
        (st = tt_find_tohost(&f, info)) != TT_ELF_OK) {
        info->has_tohost = false;
        return st;
    }
    info->entry = tt_rd32(image + 24);
    if ((info->entry & 3u) != 0 || !tt_bus_in_ram(bus, info->entry, 4)) {
        info->has_tohost = false;
        return TT_ELF_BAD_ENTRY;
    }
    if (info->has_tohost && !tt_bus_in_ram(bus, info->tohost, 8)) {
        info->has_tohost = false; /* not in RAM: cannot be watched */
    }

    tt_copy_segments(&f, bus);
    info->load_segments = count;
    return TT_ELF_OK;
}

const char *tt_elf_strerror(tt_elf_status_t status)
{
    switch (status) {
    case TT_ELF_OK:                  return "ok";
    case TT_ELF_TOO_SMALL:           return "file too small for an ELF header";
    case TT_ELF_BAD_MAGIC:           return "not an ELF file (bad magic)";
    case TT_ELF_NOT_32BIT:           return "not a 32-bit ELF file";
    case TT_ELF_NOT_LITTLE_ENDIAN:   return "not a little-endian ELF file";
    case TT_ELF_BAD_VERSION:         return "unsupported ELF version";
    case TT_ELF_NOT_EXECUTABLE:      return "not an executable (ET_EXEC)";
    case TT_ELF_NOT_RISCV:           return "not a RISC-V ELF file";
    case TT_ELF_BAD_PHDR_TABLE:      return "malformed program header table";
    case TT_ELF_NO_LOAD_SEGMENTS:    return "no loadable segments";
    case TT_ELF_SEGMENT_OUT_OF_FILE: return "segment extends past end of file";
    case TT_ELF_SEGMENT_OUT_OF_RAM:  return "segment does not fit in RAM";
    case TT_ELF_FILESZ_GT_MEMSZ:     return "segment filesz exceeds memsz";
    case TT_ELF_BAD_ENTRY:           return "entry not in RAM or misaligned";
    case TT_ELF_BAD_SHDR_TABLE:      return "malformed section header table";
    case TT_ELF_BAD_SYMTAB:          return "malformed symbol table";
    default:                         return "unknown error";
    }
}
