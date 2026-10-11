/*
 * harness.h - a deliberately tiny unit-test harness (no dependencies),
 * in the same style as FirmSeal's.
 *
 * TT_CHECK(cond) records one check and prints file:line on failure.
 * TT_CHECK_EQ(got, want) also prints both values (as 32-bit hex).
 * TT_RUN_TEST(fn) runs one test function and prints PASS/FAIL with the
 * number of checks it made; tt_test_summary() prints the totals and
 * returns the process exit code (0 only if nothing failed).
 */
#ifndef TT_TEST_HARNESS_H
#define TT_TEST_HARNESS_H

#include <stddef.h>
#include <stdint.h>

#include "bus.h"
#include "cpu.h"

void tt_test_check(int ok, const char *expr, const char *file, int line);
void tt_test_check_eq(uint32_t got, uint32_t want, const char *expr,
                      const char *file, int line);

#define TT_CHECK(cond) \
    tt_test_check((cond) != 0, #cond, __FILE__, __LINE__)
#define TT_CHECK_EQ(got, want) \
    tt_test_check_eq((uint32_t)(got), (uint32_t)(want), #got, __FILE__, \
                     __LINE__)

void tt_test_suite(const char *name);
void tt_test_run(const char *name, void (*fn)(void));
#define TT_RUN_TEST(fn) tt_test_run(#fn, fn)

int tt_test_summary(void);

/* ---- A bare machine for CPU-level tests --------------------------------
 * RAM at TT_RAM_BASE, hart reset in M-mode at TT_RAM_BASE, mtvec set to
 * TT_TEST_MTVEC, UART output captured into `console`. */
#define TT_TEST_MTVEC (TT_RAM_BASE + 0x800u)
typedef struct {
    tt_bus_t bus;
    tt_cpu_t cpu;
    char console[8192];
    size_t console_len;
} tt_machine_t;

void tt_machine_init(tt_machine_t *m);
void tt_machine_free(tt_machine_t *m);

/* Program PMP entry 15 (the lowest priority) to grant U-mode RWX on all
 * memory - what riscv-tests do - so a test can focus on one thing.
 * Without any matching entry, U-mode could not even fetch.
 * tt_machine_enter_user() does that and then switches to U-mode. */
void tt_machine_allow_user(tt_machine_t *m);
void tt_machine_enter_user(tt_machine_t *m);

/* Write instruction words to RAM starting at addr. */
void tt_machine_put(tt_machine_t *m, uint32_t addr, const uint32_t *words,
                    size_t count);

/* Write one instruction at the current pc and execute exactly one step. */
void tt_machine_exec(tt_machine_t *m, uint32_t insn);

uint32_t tt_machine_read32(tt_machine_t *m, uint32_t addr);
void tt_machine_write32(tt_machine_t *m, uint32_t addr, uint32_t value);

/* Test suites, one per file. */
void tt_test_suite_exec(void);
void tt_test_suite_csr_trap(void);
void tt_test_suite_pmp(void);
void tt_test_suite_elf(void);
void tt_test_suite_uaccess(void);
void tt_test_suite_e2e(const char *firmware_dir);

#endif /* TT_TEST_HARNESS_H */
