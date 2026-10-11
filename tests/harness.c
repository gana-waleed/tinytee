/*
 * harness.c - implementation of the tiny test harness and machine fixture.
 */
#include "harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned tt_total_checks;
static unsigned tt_total_failures;
static unsigned tt_tests_run;
static unsigned tt_tests_failed;

void tt_test_check(int ok, const char *expr, const char *file, int line)
{
    tt_total_checks++;
    if (!ok) {
        tt_total_failures++;
        printf("      FAIL %s:%d: %s\n", file, line, expr);
    }
}

void tt_test_check_eq(uint32_t got, uint32_t want, const char *expr,
                      const char *file, int line)
{
    tt_total_checks++;
    if (got != want) {
        tt_total_failures++;
        printf("      FAIL %s:%d: %s = 0x%08lx, expected 0x%08lx\n", file,
               line, expr, (unsigned long)got, (unsigned long)want);
    }
}

void tt_test_suite(const char *name)
{
    printf("\n%s\n", name);
}

void tt_test_run(const char *name, void (*fn)(void))
{
    unsigned checks_before = tt_total_checks;
    unsigned failures_before = tt_total_failures;

    fn();
    tt_tests_run++;
    if (tt_total_failures != failures_before) {
        tt_tests_failed++;
        printf("  FAIL  %s\n", name);
    } else {
        printf("  PASS  %s (%u checks)\n", name,
               tt_total_checks - checks_before);
    }
}

int tt_test_summary(void)
{
    printf("\n%u tests, %u checks: %u tests failed, %u checks failed\n",
           tt_tests_run, tt_total_checks, tt_tests_failed,
           tt_total_failures);
    return (tt_total_failures == 0) ? 0 : 1;
}

/* ---- Machine fixture ---------------------------------------------------- */

static void tt_capture_putc(void *ctx, uint8_t ch)
{
    tt_machine_t *m = ctx;

    if (m->console_len + 1 < sizeof m->console) {
        m->console[m->console_len++] = (char)ch;
        m->console[m->console_len] = '\0';
    }
}

void tt_machine_init(tt_machine_t *m)
{
    if (!tt_bus_init(&m->bus)) {
        fprintf(stderr, "out of memory\n");
        exit(2);
    }
    m->console[0] = '\0';
    m->console_len = 0;
    m->bus.putc = tt_capture_putc;
    m->bus.putc_ctx = m;
    tt_cpu_reset(&m->cpu, &m->bus, TT_RAM_BASE);
    /* Traps land at a fixed RAM address the tests can check against. */
    m->cpu.mtvec = TT_TEST_MTVEC;
}

void tt_machine_free(tt_machine_t *m)
{
    tt_bus_free(&m->bus);
}

void tt_machine_allow_user(tt_machine_t *m)
{
    uint32_t cfg3 = tt_pmp_read_cfg(&m->cpu.pmp, 3);

    /* pmpaddr = 0x7FFFFFFF: NAPOT covering the whole 2^34 space. */
    tt_pmp_write_addr(&m->cpu.pmp, 15, 0x7FFFFFFFu);
    cfg3 = (cfg3 & 0x00FFFFFFu) |
           ((uint32_t)((PMP_A_NAPOT << PMP_A_SHIFT) | PMP_R | PMP_W | PMP_X)
            << 24);
    tt_pmp_write_cfg(&m->cpu.pmp, 3, cfg3);
}

void tt_machine_enter_user(tt_machine_t *m)
{
    tt_machine_allow_user(m);
    m->cpu.priv = PRIV_U;
}

void tt_machine_write32(tt_machine_t *m, uint32_t addr, uint32_t value)
{
    if (!tt_bus_store(&m->bus, addr, 4, value)) {
        fprintf(stderr, "test bug: store to unmapped 0x%08lx\n",
                (unsigned long)addr);
        exit(2);
    }
}

uint32_t tt_machine_read32(tt_machine_t *m, uint32_t addr)
{
    uint32_t value = 0;

    if (!tt_bus_load(&m->bus, addr, 4, &value)) {
        fprintf(stderr, "test bug: load from unmapped 0x%08lx\n",
                (unsigned long)addr);
        exit(2);
    }
    return value;
}

void tt_machine_put(tt_machine_t *m, uint32_t addr, const uint32_t *words,
                    size_t count)
{
    size_t i;

    for (i = 0; i < count; i++) {
        tt_machine_write32(m, addr + 4u * (uint32_t)i, words[i]);
    }
}

void tt_machine_exec(tt_machine_t *m, uint32_t insn)
{
    tt_machine_write32(m, m->cpu.pc, insn);
    tt_cpu_step(&m->cpu);
}
