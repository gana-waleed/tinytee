/*
 * test_pmp.c - Physical Memory Protection: address matching, priority,
 * lock semantics, M-mode bypass, and the TEE's actual policy.
 */
#include <stdio.h>

#include "harness.h"
#include "layout.h"
#include "rvasm.h"

/* Build one pmpcfg byte. */
static uint8_t cfg(unsigned mode, uint8_t perms, int locked)
{
    return (uint8_t)((mode << PMP_A_SHIFT) | perms | (locked ? PMP_L : 0));
}

/* Program entry i directly (no lock checks needed in a fresh PMP, but go
 * through the real CSR interface anyway). */
static void set_entry(tt_pmp_t *pmp, unsigned i, uint32_t addr, uint8_t c)
{
    uint32_t word = tt_pmp_read_cfg(pmp, i / 4u);
    unsigned shift = 8u * (i % 4u);

    tt_pmp_write_addr(pmp, i, addr);
    word = (word & ~(0xFFu << shift)) | ((uint32_t)c << shift);
    tt_pmp_write_cfg(pmp, i / 4u, word);
}

static int allowed(const tt_pmp_t *pmp, uint32_t addr, uint8_t perm,
                   tt_priv_t priv)
{
    return tt_pmp_check(pmp, addr, 4, perm, priv);
}

static void test_reset_state_default_deny_for_user(void)
{
    tt_pmp_t pmp;

    tt_pmp_reset(&pmp);
    /* No entry matches: M-mode succeeds, U-mode fails because this hart
     * implements PMP entries. */
    TT_CHECK(allowed(&pmp, TT_RAM_BASE, PMP_R, PRIV_M));
    TT_CHECK(allowed(&pmp, TT_RAM_BASE, PMP_W, PRIV_M));
    TT_CHECK(!allowed(&pmp, TT_RAM_BASE, PMP_R, PRIV_U));
    TT_CHECK(!allowed(&pmp, TT_RAM_BASE, PMP_X, PRIV_U));
}

static void test_napot_encoding_examples(void)
{
    tt_pmp_t pmp;
    uint64_t lo, hi;

    tt_pmp_reset(&pmp);
    /* 32 KiB at 0x8000_0000: (0x80000000 >> 2) | (32768 / 8 - 1)
     *                      = 0x20000000 | 0xFFF = 0x20000FFF. */
    set_entry(&pmp, 0, 0x20000FFFu, cfg(PMP_A_NAPOT, PMP_R, 0));
    TT_CHECK(tt_pmp_entry_range(&pmp, 0, &lo, &hi));
    TT_CHECK_EQ(lo, 0x80000000u);
    TT_CHECK_EQ(hi, 0x80008000u);

    /* 16 KiB at 0x8000_8000: 0x20002000 | 0x7FF = 0x200027FF. */
    set_entry(&pmp, 1, 0x200027FFu, cfg(PMP_A_NAPOT, PMP_R, 0));
    TT_CHECK(tt_pmp_entry_range(&pmp, 1, &lo, &hi));
    TT_CHECK_EQ(lo, 0x80008000u);
    TT_CHECK_EQ(hi, 0x8000C000u);

    /* Smallest NAPOT region: no trailing ones = 8 bytes. */
    set_entry(&pmp, 2, 0x20003000u, cfg(PMP_A_NAPOT, PMP_R, 0));
    TT_CHECK(tt_pmp_entry_range(&pmp, 2, &lo, &hi));
    TT_CHECK_EQ(lo, 0x8000C000u);
    TT_CHECK_EQ(hi - lo, 8u);

    /* 0x7FFFFFFF (31 ones) covers the whole 34-bit physical space:
     * what riscv-tests use to "allow everything". */
    set_entry(&pmp, 3, 0x7FFFFFFFu, cfg(PMP_A_NAPOT, PMP_R, 0));
    TT_CHECK(tt_pmp_entry_range(&pmp, 3, &lo, &hi));
    TT_CHECK(lo == 0 && hi == ((uint64_t)1 << 34));
}

static void test_na4(void)
{
    tt_pmp_t pmp;

    tt_pmp_reset(&pmp);
    set_entry(&pmp, 0, 0x8000C000u >> 2, cfg(PMP_A_NA4, PMP_R, 0));
    TT_CHECK(allowed(&pmp, 0x8000C000u, PMP_R, PRIV_U));
    TT_CHECK(!allowed(&pmp, 0x8000C004u, PMP_R, PRIV_U));
    TT_CHECK(!allowed(&pmp, 0x8000BFFCu, PMP_R, PRIV_U));
    TT_CHECK(tt_pmp_check(&pmp, 0x8000C002u, 2, PMP_R, PRIV_U));
}

static void test_tor(void)
{
    tt_pmp_t pmp;
    uint64_t lo, hi;

    tt_pmp_reset(&pmp);
    /* Entry 0 in TOR mode starts at address 0. */
    set_entry(&pmp, 0, 0x1000u >> 2, cfg(PMP_A_TOR, PMP_R, 0));
    TT_CHECK(tt_pmp_entry_range(&pmp, 0, &lo, &hi));
    TT_CHECK(lo == 0 && hi == 0x1000u);

    /* Entry 2 uses pmpaddr1 as its base even though entry 1 is OFF. */
    set_entry(&pmp, 1, 0x80010000u >> 2, cfg(PMP_A_OFF, 0, 0));
    set_entry(&pmp, 2, 0x80018000u >> 2, cfg(PMP_A_TOR, PMP_R | PMP_X, 0));
    TT_CHECK(allowed(&pmp, 0x80010000u, PMP_X, PRIV_U));
    TT_CHECK(allowed(&pmp, 0x80017FFCu, PMP_X, PRIV_U));
    TT_CHECK(!allowed(&pmp, 0x80018000u, PMP_X, PRIV_U)); /* top excluded */
    TT_CHECK(!allowed(&pmp, 0x8000FFFCu, PMP_X, PRIV_U));
    TT_CHECK(!allowed(&pmp, 0x80010000u, PMP_W, PRIV_U));

    /* A TOR range whose top is not above its bottom matches nothing. */
    set_entry(&pmp, 3, 0x80010000u >> 2, cfg(PMP_A_TOR, PMP_R, 0));
    TT_CHECK(!tt_pmp_entry_range(&pmp, 3, &lo, &hi));
}

static void test_lowest_entry_wins(void)
{
    tt_pmp_t pmp;
    const uint32_t base = 0x80020000u;

    tt_pmp_reset(&pmp);
    /* Entry 0: read-only 16 bytes. Entry 1: RW over 4 KiB around it. */
    set_entry(&pmp, 0, (base >> 2) | 0x1u, cfg(PMP_A_NAPOT, PMP_R, 0));
    set_entry(&pmp, 1, (base >> 2) | 0x1FFu, cfg(PMP_A_NAPOT, PMP_R | PMP_W, 0));
    TT_CHECK(!allowed(&pmp, base, PMP_W, PRIV_U));        /* entry 0 wins */
    TT_CHECK(!allowed(&pmp, base + 12u, PMP_W, PRIV_U));
    TT_CHECK(allowed(&pmp, base + 16u, PMP_W, PRIV_U));   /* only entry 1 */
    TT_CHECK(allowed(&pmp, base + 0xFFCu, PMP_W, PRIV_U));
    TT_CHECK(!allowed(&pmp, base + 0x1000u, PMP_R, PRIV_U)); /* no match */

    /* Swap priorities: now the RW entry shadows the read-only one. */
    tt_pmp_reset(&pmp);
    set_entry(&pmp, 0, (base >> 2) | 0x1FFu, cfg(PMP_A_NAPOT, PMP_R | PMP_W, 0));
    set_entry(&pmp, 1, (base >> 2) | 0x1u, cfg(PMP_A_NAPOT, PMP_R, 0));
    TT_CHECK(allowed(&pmp, base, PMP_W, PRIV_U));
}

static void test_partial_match_fails(void)
{
    tt_pmp_t pmp;

    tt_pmp_reset(&pmp);
    /* 8-byte RW region; an 8-byte access starting 4 bytes inside it
     * matches only half its bytes: denied, even for M-mode. (With aligned
     * accesses of <= 4 bytes this cannot happen, because every region is
     * a multiple of 4 bytes - the rule is tested directly here.) */
    set_entry(&pmp, 0, 0x80030000u >> 2, cfg(PMP_A_NAPOT, PMP_R | PMP_W, 0));
    TT_CHECK(tt_pmp_check(&pmp, 0x80030000u, 8, PMP_R, PRIV_U));
    TT_CHECK(!tt_pmp_check(&pmp, 0x80030004u, 8, PMP_R, PRIV_U));
    TT_CHECK(!tt_pmp_check(&pmp, 0x80030004u, 8, PMP_R, PRIV_M));
    TT_CHECK(!tt_pmp_check(&pmp, 0x8002FFFCu, 8, PMP_R, PRIV_M));
}

static void test_machine_mode_bypasses_unlocked_entries(void)
{
    tt_pmp_t pmp;

    tt_pmp_reset(&pmp);
    set_entry(&pmp, 0, (VAULT_BASE >> 2) | 0x1FFu, cfg(PMP_A_NAPOT, 0, 0));
    TT_CHECK(allowed(&pmp, VAULT_BASE, PMP_R, PRIV_M));
    TT_CHECK(allowed(&pmp, VAULT_BASE, PMP_W, PRIV_M));
    TT_CHECK(!allowed(&pmp, VAULT_BASE, PMP_R, PRIV_U));
}

static void test_lock_bit(void)
{
    tt_pmp_t pmp;

    tt_pmp_reset(&pmp);
    /* Locked R-X: now enforced on M-mode too. */
    set_entry(&pmp, 0, 0x20000FFFu, cfg(PMP_A_NAPOT, PMP_R | PMP_X, 1));
    TT_CHECK(allowed(&pmp, 0x80000000u, PMP_R, PRIV_M));
    TT_CHECK(allowed(&pmp, 0x80000000u, PMP_X, PRIV_M));
    TT_CHECK(!allowed(&pmp, 0x80000000u, PMP_W, PRIV_M));
    /* ...and, with standard PMP, to U-mode with the same permissions. */
    TT_CHECK(allowed(&pmp, 0x80000000u, PMP_R, PRIV_U));
    TT_CHECK(!allowed(&pmp, 0x80000000u, PMP_W, PRIV_U));

    /* Writes to the locked byte and address are ignored; the other bytes
     * of the same pmpcfg register still change. */
    tt_pmp_write_cfg(&pmp, 0, 0x0000181Fu); /* entry 0 RWX, entry 1 NAPOT */
    TT_CHECK_EQ(pmp.cfg[0], cfg(PMP_A_NAPOT, PMP_R | PMP_X, 1));
    TT_CHECK_EQ(pmp.cfg[1], cfg(PMP_A_NAPOT, 0, 0));
    tt_pmp_write_addr(&pmp, 0, 0);
    TT_CHECK_EQ(pmp.addr[0], 0x20000FFFu);

    /* A locked entry with no permissions denies M-mode as well. */
    set_entry(&pmp, 2, (VAULT_BASE >> 2) | 0x1FFu, cfg(PMP_A_NAPOT, 0, 1));
    TT_CHECK(!allowed(&pmp, VAULT_BASE, PMP_R, PRIV_M));
}

static void test_lock_protects_tor_base(void)
{
    tt_pmp_t pmp;

    tt_pmp_reset(&pmp);
    set_entry(&pmp, 4, 0x80010000u >> 2, cfg(PMP_A_OFF, 0, 0));
    set_entry(&pmp, 5, 0x80018000u >> 2, cfg(PMP_A_TOR, PMP_R, 1));
    /* pmpaddr4 is the bottom of locked TOR entry 5: frozen. */
    tt_pmp_write_addr(&pmp, 4, 0);
    TT_CHECK_EQ(pmp.addr[4], 0x80010000u >> 2);

    /* If entry 5 were locked NAPOT instead, pmpaddr4 stays writable. */
    tt_pmp_reset(&pmp);
    set_entry(&pmp, 5, 0x20000FFFu, cfg(PMP_A_NAPOT, PMP_R, 1));
    tt_pmp_write_addr(&pmp, 4, 0x1234u);
    TT_CHECK_EQ(pmp.addr[4], 0x1234u);
}

static void test_cfg_legalization(void)
{
    tt_pmp_t pmp;

    tt_pmp_reset(&pmp);
    /* W without R is reserved: W is dropped. Bits 6:5 read as zero. */
    tt_pmp_write_cfg(&pmp, 0, 0x7Au); /* 0b0111_1010: A=NAPOT, W, bits 5,6 */
    TT_CHECK_EQ(pmp.cfg[0], PMP_A_NAPOT << PMP_A_SHIFT);
}

static void test_pmp_through_cpu(void)
{
    tt_machine_t m;
    const uint32_t data = TT_RAM_BASE + 0x2000u;
    const uint32_t program[] = {
        rv_load("lw", A0, A1, 0),   /* +0  allowed (R) */
        rv_store("sw", A0, A1, 0),  /* +4  denied (no W) */
    };

    tt_machine_init(&m);
    tt_machine_put(&m, TT_RAM_BASE, program, 2);
    /* Entry 0: code page R-X. Entry 1: data page read-only. */
    set_entry(&m.cpu.pmp, 0, (TT_RAM_BASE >> 2) | 0x1FFu,
              cfg(PMP_A_NAPOT, PMP_R | PMP_X, 0));
    set_entry(&m.cpu.pmp, 1, (data >> 2) | 0x1FFu,
              cfg(PMP_A_NAPOT, PMP_R, 0));
    tt_machine_write32(&m, data, 0xCAFEF00Du);
    m.cpu.x[A1] = data;
    m.cpu.priv = PRIV_U;

    tt_cpu_step(&m.cpu);
    TT_CHECK_EQ(m.cpu.x[A0], 0xCAFEF00Du);
    tt_cpu_step(&m.cpu);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_STORE_ACCESS_FAULT);
    TT_CHECK_EQ(m.cpu.mtval, data);
    TT_CHECK_EQ(m.cpu.mepc, TT_RAM_BASE + 4u);

    /* Fetching from the data page (no X) faults on the fetch itself. */
    m.cpu.priv = PRIV_U;
    m.cpu.pc = data;
    tt_cpu_step(&m.cpu);
    TT_CHECK_EQ(m.cpu.mcause, CAUSE_FETCH_ACCESS_FAULT);
    TT_CHECK_EQ(m.cpu.mtval, data);
    tt_machine_free(&m);
}

/* The exact plan the secure monitor programs (firmware/monitor/monitor.c),
 * checked as a policy table: who may do what, where. */
static void test_tee_policy(void)
{
    typedef struct {
        uint32_t addr;
        uint8_t perm;
        tt_priv_t priv;
        int expect;
    } tt_case_t;
    static const tt_case_t cases[] = {
        { VAULT_BASE,          PMP_R, PRIV_U, 0 }, /* the whole point */
        { VAULT_BASE + 0xFFC,  PMP_R, PRIV_U, 0 },
        { VAULT_BASE,          PMP_R, PRIV_M, 1 }, /* monitor uses the key */
        { MON_DATA_BASE,       PMP_R, PRIV_U, 0 },
        { MON_DATA_BASE,       PMP_W, PRIV_U, 0 },
        { MON_DATA_BASE,       PMP_W, PRIV_M, 1 },
        { MON_TEXT_BASE,       PMP_W, PRIV_M, 0 }, /* locked: immutable */
        { MON_TEXT_BASE,       PMP_X, PRIV_M, 1 },
        { MON_TEXT_BASE,       PMP_W, PRIV_U, 0 },
        { MON_TEXT_BASE,       PMP_R, PRIV_U, 1 }, /* documented trade-off */
        { APP_TEXT_BASE,       PMP_X, PRIV_U, 1 },
        { APP_TEXT_BASE,       PMP_W, PRIV_U, 0 }, /* W^X */
        { APP_DATA_BASE,       PMP_W, PRIV_U, 1 },
        { APP_DATA_BASE,       PMP_X, PRIV_U, 0 }, /* W^X */
        { APP_END - 4,         PMP_W, PRIV_U, 1 },
        { APP_END,             PMP_R, PRIV_U, 0 }, /* default deny */
        { TT_UART_BASE,        PMP_W, PRIV_U, 0 },
        { TT_UART_BASE,        PMP_W, PRIV_M, 1 },
    };
    tt_pmp_t pmp;
    size_t i;

    tt_pmp_reset(&pmp);
    tt_pmp_write_addr(&pmp, 0, (MON_TEXT_BASE >> 2) | (MON_TEXT_SIZE / 8 - 1));
    tt_pmp_write_addr(&pmp, 1, (MON_DATA_BASE >> 2) | (MON_DATA_SIZE / 8 - 1));
    tt_pmp_write_addr(&pmp, 2, (VAULT_BASE >> 2) | (VAULT_SIZE / 8 - 1));
    tt_pmp_write_addr(&pmp, 3, (uint32_t)APP_TEXT_BASE >> 2);
    tt_pmp_write_addr(&pmp, 4, (uint32_t)APP_DATA_BASE >> 2);
    tt_pmp_write_addr(&pmp, 5, (uint32_t)APP_END >> 2);
    tt_pmp_write_cfg(&pmp, 1, cfg(PMP_A_TOR, PMP_R | PMP_X, 0) |
                              (uint32_t)cfg(PMP_A_TOR, PMP_R | PMP_W, 0) << 8);
    tt_pmp_write_cfg(&pmp, 0, cfg(PMP_A_NAPOT, PMP_R | PMP_X, 1) |
                              (uint32_t)cfg(PMP_A_NAPOT, 0, 0) << 8 |
                              (uint32_t)cfg(PMP_A_NAPOT, 0, 0) << 16);

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int got = allowed(&pmp, cases[i].addr, cases[i].perm, cases[i].priv);

        if (got != cases[i].expect) {
            printf("      case %u: addr 0x%08lx perm %u priv %d -> %d\n",
                   (unsigned)i, (unsigned long)cases[i].addr,
                   (unsigned)cases[i].perm, (int)cases[i].priv, got);
        }
        TT_CHECK(got == cases[i].expect);
    }
}

void tt_test_suite_pmp(void)
{
    tt_test_suite("Physical Memory Protection");
    TT_RUN_TEST(test_reset_state_default_deny_for_user);
    TT_RUN_TEST(test_napot_encoding_examples);
    TT_RUN_TEST(test_na4);
    TT_RUN_TEST(test_tor);
    TT_RUN_TEST(test_lowest_entry_wins);
    TT_RUN_TEST(test_partial_match_fails);
    TT_RUN_TEST(test_machine_mode_bypasses_unlocked_entries);
    TT_RUN_TEST(test_lock_bit);
    TT_RUN_TEST(test_lock_protects_tor_base);
    TT_RUN_TEST(test_cfg_legalization);
    TT_RUN_TEST(test_pmp_through_cpu);
    TT_RUN_TEST(test_tee_policy);
}
