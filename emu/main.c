/*
 * main.c - the tinytee command-line front end.
 *
 *   tinytee [--trace] [--max-insns N] [--stats] program.elf
 *
 * Loads an RV32 ELF executable into the emulated board's RAM, resets the
 * hart at the ELF entry point (in M-mode, like real hardware) and runs it
 * until the program ends itself through the test finisher or `tohost`.
 *
 * Exit status: the program's own exit code; 2 for a usage error, 3 if the
 * ELF file cannot be read or is rejected, 124 if --max-insns was reached.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bus.h"
#include "cpu.h"
#include "elf.h"

#define TT_EXIT_USAGE     2
#define TT_EXIT_LOAD      3
#define TT_EXIT_TIMEOUT   124
#define TT_MAX_FILE_SIZE  (16u * 1024u * 1024u) /* refuse absurd inputs */

typedef struct {
    bool trace;
    bool stats;
    uint64_t max_insns; /* 0 = unlimited */
    const char *path;
} tt_options_t;

static void tt_usage(void)
{
    fprintf(stderr,
            "usage: tinytee [--trace] [--max-insns N] [--stats] program.elf\n"
            "  --trace        print pc, instruction and privilege mode "
            "for every step\n"
            "  --max-insns N  stop after N steps (exit status 124)\n"
            "  --stats        report instructions/second when done\n");
}

static bool tt_parse_u64(const char *text, uint64_t *out)
{
    char *end;
    unsigned long long v;

    if (text[0] < '0' || text[0] > '9') {
        return false; /* also rejects "-1", which strtoull would accept */
    }
    errno = 0;
    v = strtoull(text, &end, 10);
    if (errno != 0 || *end != '\0') {
        return false;
    }
    *out = (uint64_t)v;
    return true;
}

static bool tt_parse_args(int argc, char **argv, tt_options_t *opt)
{
    int i;

    opt->trace = false;
    opt->stats = false;
    opt->max_insns = 0;
    opt->path = NULL;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--trace") == 0) {
            opt->trace = true;
        } else if (strcmp(argv[i], "--stats") == 0) {
            opt->stats = true;
        } else if (strcmp(argv[i], "--max-insns") == 0 && i + 1 < argc) {
            if (!tt_parse_u64(argv[++i], &opt->max_insns)) {
                return false;
            }
        } else if (argv[i][0] == '-' || opt->path != NULL) {
            return false; /* unknown option, or a second file name */
        } else {
            opt->path = argv[i];
        }
    }
    return opt->path != NULL;
}

/* Read a whole file into a malloc'd buffer (at most TT_MAX_FILE_SIZE).
 * Reads in chunks, so it also works for pipes and never trusts a size
 * reported by the file system. */
static bool tt_read_file(const char *path, uint8_t **data, size_t *size)
{
    FILE *fp = fopen(path, "rb");
    uint8_t *buf = NULL;
    size_t len = 0, cap = 0;

    if (fp == NULL) {
        return false;
    }
    for (;;) {
        size_t n;

        if (len == cap) {
            uint8_t *bigger;

            if (cap >= TT_MAX_FILE_SIZE) {
                break; /* too big: rejected below */
            }
            cap = (cap == 0) ? 65536u : cap * 2u;
            bigger = realloc(buf, cap);
            if (bigger == NULL) {
                break;
            }
            buf = bigger;
        }
        n = fread(buf + len, 1, cap - len, fp);
        len += n;
        if (n == 0) {
            break;
        }
    }
    if (ferror(fp) || !feof(fp)) {
        fclose(fp);
        free(buf);
        return false;
    }
    fclose(fp);
    *data = buf;
    *size = len;
    return true;
}

/* Load the ELF file into the bus's RAM. Prints the reason on failure. */
static bool tt_load_program(const char *path, tt_bus_t *bus,
                            tt_elf_info_t *info)
{
    uint8_t *image = NULL;
    size_t size = 0;
    tt_elf_status_t st;

    if (!tt_read_file(path, &image, &size)) {
        fprintf(stderr, "tinytee: cannot read '%s' (missing, unreadable "
                        "or larger than %u bytes)\n",
                path, TT_MAX_FILE_SIZE);
        return false;
    }
    st = tt_elf_load(image, size, bus, info);
    free(image);
    if (st != TT_ELF_OK) {
        fprintf(stderr, "tinytee: rejected '%s': %s\n", path,
                tt_elf_strerror(st));
        return false;
    }
    return true;
}

static void tt_report(const tt_cpu_t *cpu, const tt_options_t *opt,
                      double seconds)
{
    /* Flush the firmware's console output first so the report comes
     * after it even when stdout and stderr go to the same pipe. */
    fflush(stdout);
    if (cpu->bus->halted) {
        fprintf(stderr, "tinytee: program exited with code %d after %llu "
                        "instructions\n",
                cpu->bus->exit_code, (unsigned long long)cpu->minstret);
    } else {
        fprintf(stderr, "tinytee: stopped after the --max-insns limit of "
                        "%llu steps (pc=0x%08lx)\n",
                (unsigned long long)opt->max_insns, (unsigned long)cpu->pc);
    }
    if (opt->stats) {
        fprintf(stderr, "tinytee: %.3f s CPU time, %.1f million "
                        "instructions/second\n",
                seconds, seconds > 0 ? (double)cpu->minstret / seconds / 1e6
                                     : 0.0);
    }
}

int main(int argc, char **argv)
{
    tt_options_t opt;
    tt_bus_t bus;
    tt_cpu_t cpu;
    tt_elf_info_t info;
    clock_t start;
    double seconds;
    int status;

    if (!tt_parse_args(argc, argv, &opt)) {
        tt_usage();
        return TT_EXIT_USAGE;
    }
    if (!tt_bus_init(&bus)) {
        fprintf(stderr, "tinytee: out of memory\n");
        return TT_EXIT_LOAD;
    }
    if (!tt_load_program(opt.path, &bus, &info)) {
        tt_bus_free(&bus);
        return TT_EXIT_LOAD;
    }
    bus.has_tohost = info.has_tohost;
    bus.tohost = info.tohost;

    tt_cpu_reset(&cpu, &bus, info.entry);
    cpu.trace = opt.trace;

    start = clock();
    tt_cpu_run(&cpu, opt.max_insns);
    seconds = (double)(clock() - start) / CLOCKS_PER_SEC;

    tt_report(&cpu, &opt, seconds);
    status = bus.halted ? bus.exit_code : TT_EXIT_TIMEOUT;
    tt_bus_free(&bus);
    return status;
}
