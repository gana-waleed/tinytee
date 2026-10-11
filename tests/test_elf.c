/*
 * test_elf.c - the ELF loader must load valid files and reject every kind
 * of malformed file cleanly (never crash, never write outside RAM, never
 * leave a half-loaded image). Includes a seeded mutation-fuzz loop.
 */
#include <stdio.h>
#include <string.h>

#include "elf.h"
#include "harness.h"

/* ---- A small valid RV32 executable, built byte by byte -----------------
 *
 *   0x000  ELF header (52 bytes)
 *   0x034  program header 0: PT_LOAD  file 0x100 (16 B) -> 0x80000000,
 *                                     memsz 32 (16 bytes of .bss)
 *   0x054  program header 1: PT_LOAD  file 0x110 (8 B)  -> 0x80001000
 *   0x100  segment 0 bytes, 0x110 segment 1 bytes
 *   0x120  .strtab  "\0tohost\0"
 *   0x128  .symtab  2 symbols: null, tohost = 0x80001000
 *   0x148  section headers: null, .symtab, .strtab
 */
#define IMG_CAP      512u
#define IMG_SIZE     0x1C0u
#define PH0          0x34u
#define PH1          0x54u
#define SH1          (0x148u + 40u)
#define SH2          (0x148u + 80u)
#define SYM1         (0x128u + 16u)

static void wr16(uint8_t *p, uint32_t off, uint32_t v)
{
    p[off] = (uint8_t)v;
    p[off + 1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t off, uint32_t v)
{
    wr16(p, off, v & 0xFFFFu);
    wr16(p, off + 2, v >> 16);
}

static void phdr(uint8_t *img, uint32_t at, uint32_t offset, uint32_t paddr,
                 uint32_t filesz, uint32_t memsz)
{
    wr32(img, at + 0, 1);        /* PT_LOAD */
    wr32(img, at + 4, offset);
    wr32(img, at + 8, paddr);    /* p_vaddr */
    wr32(img, at + 12, paddr);   /* p_paddr */
    wr32(img, at + 16, filesz);
    wr32(img, at + 20, memsz);
    wr32(img, at + 24, 5);       /* R+X */
    wr32(img, at + 28, 4);
}

static void shdr(uint8_t *img, uint32_t at, uint32_t type, uint32_t offset,
                 uint32_t size, uint32_t link, uint32_t entsize)
{
    wr32(img, at + 4, type);
    wr32(img, at + 16, offset);
    wr32(img, at + 20, size);
    wr32(img, at + 24, link);
    wr32(img, at + 36, entsize);
}

static size_t build_elf(uint8_t *img)
{
    uint32_t i;

    memset(img, 0, IMG_CAP);
    img[0] = 0x7F; img[1] = 'E'; img[2] = 'L'; img[3] = 'F';
    img[4] = 1;                      /* ELFCLASS32 */
    img[5] = 1;                      /* little-endian */
    img[6] = 1;                      /* EV_CURRENT */
    wr16(img, 16, 2);                /* ET_EXEC */
    wr16(img, 18, 243);              /* EM_RISCV */
    wr32(img, 20, 1);                /* e_version */
    wr32(img, 24, TT_RAM_BASE);      /* e_entry */
    wr32(img, 28, PH0);              /* e_phoff */
    wr32(img, 32, 0x148);            /* e_shoff */
    wr16(img, 40, 52);               /* e_ehsize */
    wr16(img, 42, 32);               /* e_phentsize */
    wr16(img, 44, 2);                /* e_phnum */
    wr16(img, 46, 40);               /* e_shentsize */
    wr16(img, 48, 3);                /* e_shnum */

    phdr(img, PH0, 0x100, TT_RAM_BASE, 16, 32);
    phdr(img, PH1, 0x110, TT_RAM_BASE + 0x1000u, 8, 8);
    for (i = 0; i < 24; i++) {
        img[0x100 + i] = (uint8_t)(0xA0 + i);
    }
    memcpy(img + 0x120, "\0tohost\0", 8);
    wr32(img, SYM1 + 0, 1);                       /* st_name -> "tohost" */
    wr32(img, SYM1 + 4, TT_RAM_BASE + 0x1000u);   /* st_value */
    shdr(img, SH1, 2, 0x128, 32, 2, 16);          /* SHT_SYMTAB */
    shdr(img, SH2, 3, 0x120, 8, 0, 0);            /* SHT_STRTAB */
    return IMG_SIZE;
}

static tt_elf_status_t load(const uint8_t *img, size_t size,
                            tt_elf_info_t *info)
{
    tt_bus_t bus;
    tt_elf_status_t st;

    tt_bus_init(&bus);
    st = tt_elf_load(img, size, &bus, info);
    tt_bus_free(&bus);
    return st;
}

static void test_valid_file_loads(void)
{
    uint8_t img[IMG_CAP];
    size_t size = build_elf(img);
    tt_bus_t bus;
    tt_elf_info_t info;
    uint8_t *ram;

    tt_bus_init(&bus);
    memset(bus.ram, 0xEE, 0x2000);               /* garbage to overwrite */
    TT_CHECK_EQ(tt_elf_load(img, size, &bus, &info), TT_ELF_OK);
    TT_CHECK_EQ(info.entry, TT_RAM_BASE);
    TT_CHECK_EQ(info.load_segments, 2);
    TT_CHECK(info.has_tohost);
    TT_CHECK_EQ(info.tohost, TT_RAM_BASE + 0x1000u);
    ram = bus.ram;
    TT_CHECK_EQ(ram[0], 0xA0);
    TT_CHECK_EQ(ram[15], 0xAF);
    TT_CHECK_EQ(ram[16], 0x00);      /* .bss part of segment 0: zeroed */
    TT_CHECK_EQ(ram[31], 0x00);
    TT_CHECK_EQ(ram[32], 0xEE);      /* beyond memsz: untouched */
    TT_CHECK_EQ(ram[0x1000], 0xB0);
    tt_bus_free(&bus);
}

typedef struct {
    const char *what;
    uint32_t offset, width, value;    /* patch 1 (width 1, 2 or 4) */
    uint32_t offset2, width2, value2; /* optional patch 2 (width2 0: none) */
    tt_elf_status_t expect;
} tt_elf_case_t;

static void apply(uint8_t *img, uint32_t off, uint32_t width, uint32_t v)
{
    if (width == 1) {
        img[off] = (uint8_t)v;
    } else if (width == 2) {
        wr16(img, off, v);
    } else if (width == 4) {
        wr32(img, off, v);
    }
}

static void test_malformed_files_are_rejected(void)
{
    static const tt_elf_case_t cases[] = {
        { "bad magic",          0, 1, 0x7E, 0, 0, 0, TT_ELF_BAD_MAGIC },
        { "ELFCLASS64",         4, 1, 2, 0, 0, 0, TT_ELF_NOT_32BIT },
        { "big-endian",         5, 1, 2, 0, 0, 0, TT_ELF_NOT_LITTLE_ENDIAN },
        { "EI_VERSION 0",       6, 1, 0, 0, 0, 0, TT_ELF_BAD_VERSION },
        { "e_version 2",       20, 4, 2, 0, 0, 0, TT_ELF_BAD_VERSION },
        { "ET_DYN",            16, 2, 3, 0, 0, 0, TT_ELF_NOT_EXECUTABLE },
        { "EM_ARM",            18, 2, 40, 0, 0, 0, TT_ELF_NOT_RISCV },
        { "phentsize 56",      42, 2, 56, 0, 0, 0, TT_ELF_BAD_PHDR_TABLE },
        { "phnum 0",           44, 2, 0, 0, 0, 0, TT_ELF_BAD_PHDR_TABLE },
        { "phnum 65535",       44, 2, 65535, 0, 0, 0, TT_ELF_BAD_PHDR_TABLE },
        { "phoff wraps",       28, 4, 0xFFFFFFF0u, 0, 0, 0, TT_ELF_BAD_PHDR_TABLE },
        { "phdrs past EOF",    28, 4, IMG_SIZE - 40, 0, 0, 0, TT_ELF_BAD_PHDR_TABLE },
        { "p_offset wraps",    PH0 + 4, 4, 0xFFFFFFFFu, 0, 0, 0, TT_ELF_SEGMENT_OUT_OF_FILE },
        { "data past EOF",     PH0 + 4, 4, IMG_SIZE - 8, 0, 0, 0, TT_ELF_SEGMENT_OUT_OF_FILE },
        { "filesz > memsz",    PH0 + 16, 4, 64, 0, 0, 0, TT_ELF_FILESZ_GT_MEMSZ },
        { "paddr below RAM",   PH0 + 12, 4, 0x1000, 0, 0, 0, TT_ELF_SEGMENT_OUT_OF_RAM },
        { "crosses RAM end",   PH0 + 12, 4, TT_RAM_BASE + TT_RAM_SIZE - 16, 0, 0, 0,
          TT_ELF_SEGMENT_OUT_OF_RAM },
        { "paddr+memsz wraps", PH0 + 12, 4, 0xFFFFFFF0u, 0, 0, 0, TT_ELF_SEGMENT_OUT_OF_RAM },
        { "memsz 4 GiB",       PH0 + 20, 4, 0xFFFFFFFFu, 0, 0, 0, TT_ELF_SEGMENT_OUT_OF_RAM },
        { "no PT_LOAD",        PH0, 4, 4, PH1, 4, 4, TT_ELF_NO_LOAD_SEGMENTS },
        { "entry outside RAM", 24, 4, 0x10000000u, 0, 0, 0, TT_ELF_BAD_ENTRY },
        { "entry misaligned",  24, 4, TT_RAM_BASE + 2, 0, 0, 0, TT_ELF_BAD_ENTRY },
        { "shentsize 64",      46, 2, 64, 0, 0, 0, TT_ELF_BAD_SHDR_TABLE },
        { "shoff past EOF",    32, 4, 0xFFFFFF00u, 0, 0, 0, TT_ELF_BAD_SHDR_TABLE },
        { "shnum 1000",        48, 2, 1000, 0, 0, 0, TT_ELF_BAD_SHDR_TABLE },
        { "symtab bad link",   SH1 + 24, 4, 99, 0, 0, 0, TT_ELF_BAD_SYMTAB },
        { "strtab wraps",      SH2 + 16, 4, 0xFFFFFFF0u, 0, 0, 0, TT_ELF_BAD_SYMTAB },
        { "symtab entsize 0",  SH1 + 36, 4, 0, 0, 0, 0, TT_ELF_BAD_SYMTAB },
    };
    size_t i;

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        uint8_t img[IMG_CAP];
        size_t size = build_elf(img);
        tt_elf_info_t info;
        tt_elf_status_t st;

        apply(img, cases[i].offset, cases[i].width, cases[i].value);
        apply(img, cases[i].offset2, cases[i].width2, cases[i].value2);
        st = load(img, size, &info);
        if (st != cases[i].expect) {
            printf("      case '%s': got '%s'\n", cases[i].what,
                   tt_elf_strerror(st));
        }
        TT_CHECK_EQ(st, cases[i].expect);
    }
}

static void test_truncated_files_are_rejected(void)
{
    uint8_t img[IMG_CAP];
    tt_elf_info_t info;

    build_elf(img);
    TT_CHECK_EQ(load(img, 0, &info), TT_ELF_TOO_SMALL);
    TT_CHECK_EQ(load(img, 51, &info), TT_ELF_TOO_SMALL);
    TT_CHECK_EQ(load(img, 52, &info), TT_ELF_BAD_PHDR_TABLE);
    TT_CHECK_EQ(load(img, PH1 + 31, &info), TT_ELF_BAD_PHDR_TABLE);
    TT_CHECK_EQ(load(img, 0x105, &info), TT_ELF_SEGMENT_OUT_OF_FILE);
    TT_CHECK_EQ(load(img, 0x150, &info), TT_ELF_BAD_SHDR_TABLE);
}

static void test_unterminated_symbol_name_is_harmless(void)
{
    uint8_t img[IMG_CAP];
    size_t size = build_elf(img);
    tt_elf_info_t info;

    /* A name offset past the string table is not an error, just no match;
     * the loader must not read beyond the table looking for a NUL. */
    wr32(img, SYM1, 1000);
    TT_CHECK_EQ(load(img, size, &info), TT_ELF_OK);
    TT_CHECK(!info.has_tohost);
    /* "tohost" without its terminator at the very end of the table. */
    build_elf(img);
    wr32(img, SH2 + 20, 7); /* strtab size 7: "\0tohost" */
    TT_CHECK_EQ(load(img, size, &info), TT_ELF_OK);
    TT_CHECK(!info.has_tohost);
}

static void test_rejected_file_leaves_ram_untouched(void)
{
    uint8_t img[IMG_CAP];
    size_t size = build_elf(img);
    tt_bus_t bus;
    tt_elf_info_t info;

    /* Segment 0 is fine, segment 1 points outside RAM. Because all
     * segments are validated before any is copied, segment 0's target
     * must still hold the old contents. */
    wr32(img, PH1 + 12, 0x00000100u);
    tt_bus_init(&bus);
    memset(bus.ram, 0xEE, 64);
    TT_CHECK_EQ(tt_elf_load(img, size, &bus, &info),
                TT_ELF_SEGMENT_OUT_OF_RAM);
    TT_CHECK_EQ(bus.ram[0], 0xEE);
    TT_CHECK_EQ(bus.ram[20], 0xEE);
    TT_CHECK(!info.has_tohost);
    tt_bus_free(&bus);
}

/* xorshift32: tiny deterministic PRNG, so a failing fuzz case can be
 * replayed exactly from the seed. */
static uint32_t tt_rand(uint32_t *state)
{
    uint32_t x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_mutation_fuzz(void)
{
    enum { ITERATIONS = 20000 };
    uint8_t base[IMG_CAP];
    size_t base_size = build_elf(base);
    uint32_t seed = 0x7E57E1Fu;
    unsigned accepted = 0, rejected = 0, bad_ok = 0;
    tt_bus_t bus;
    unsigned it;

    tt_bus_init(&bus);
    for (it = 0; it < ITERATIONS; it++) {
        uint8_t img[IMG_CAP];
        size_t size = base_size;
        unsigned flips = 1 + tt_rand(&seed) % 4u;
        tt_elf_info_t info;
        unsigned f;

        memcpy(img, base, sizeof img);
        for (f = 0; f < flips; f++) {
            /* Bias mutations toward the headers, where the parsing is. */
            uint32_t r = tt_rand(&seed);
            uint32_t span = (r & 1u) ? 0x74u : (uint32_t)base_size;
            uint32_t off = (r >> 1) % span;

            if (off >= 0x74u && (r & 2u)) {
                off = 0x128u + off % (uint32_t)(base_size - 0x128u);
            }
            img[off] = (uint8_t)(tt_rand(&seed) >> 24);
        }
        if (tt_rand(&seed) % 8u == 0) {
            size = tt_rand(&seed) % (base_size + 1u); /* truncate */
        }
        if (tt_elf_load(img, size, &bus, &info) == TT_ELF_OK) {
            accepted++;
            /* Whatever was accepted must be sane. */
            if (!tt_bus_in_ram(&bus, info.entry, 4) || (info.entry & 3u)) {
                bad_ok++;
            }
        } else {
            rejected++;
        }
    }
    tt_bus_free(&bus);
    printf("      fuzz: %d mutated files, %u accepted, %u rejected\n",
           ITERATIONS, accepted, rejected);
    TT_CHECK(accepted > 0);  /* harmless mutations still load */
    TT_CHECK(rejected > 0);  /* harmful ones are caught */
    TT_CHECK_EQ(bad_ok, 0);
}

static void test_random_garbage(void)
{
    uint32_t seed = 12345u;
    unsigned it, accepted = 0;
    tt_bus_t bus;

    tt_bus_init(&bus);
    for (it = 0; it < 5000; it++) {
        uint8_t img[IMG_CAP];
        size_t size = tt_rand(&seed) % sizeof img;
        tt_elf_info_t info;
        size_t i;

        for (i = 0; i < sizeof img; i++) {
            img[i] = (uint8_t)tt_rand(&seed);
        }
        memcpy(img, "\x7F" "ELF\x01\x01\x01", 7); /* get past the magic */
        if (tt_elf_load(img, size, &bus, &info) == TT_ELF_OK) {
            accepted++;
        }
    }
    tt_bus_free(&bus);
    TT_CHECK_EQ(accepted, 0);
}

void tt_test_suite_elf(void)
{
    tt_test_suite("ELF32 loader");
    TT_RUN_TEST(test_valid_file_loads);
    TT_RUN_TEST(test_malformed_files_are_rejected);
    TT_RUN_TEST(test_truncated_files_are_rejected);
    TT_RUN_TEST(test_unterminated_symbol_name_is_harmless);
    TT_RUN_TEST(test_rejected_file_leaves_ram_untouched);
    TT_RUN_TEST(test_mutation_fuzz);
    TT_RUN_TEST(test_random_garbage);
}
