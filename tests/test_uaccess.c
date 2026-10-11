/*
 * test_uaccess.c - the monitor's pointer validation (firmware/monitor/
 * uaccess.c, compiled for the host): the confused-deputy defence.
 */
#include "harness.h"
#include "layout.h"
#include "uaccess.h"

/* The check a hurried programmer writes. Kept here only to show, in a
 * test, why it is wrong. */
static int naive_within(uint32_t addr, uint32_t len, uint32_t base,
                        uint32_t size)
{
    return addr >= base && addr + len <= base + size;
}

static void test_range_within_edges(void)
{
    const uint32_t base = 0x1000, size = 0x100;

    TT_CHECK(tee_range_within(0x1000, 0x100, base, size));  /* exact fit */
    TT_CHECK(tee_range_within(0x1080, 0x80, base, size));   /* to the end */
    TT_CHECK(tee_range_within(0x1100, 0, base, size));      /* empty at end */
    TT_CHECK(!tee_range_within(0x1100, 1, base, size));     /* one past */
    TT_CHECK(!tee_range_within(0x0FFF, 2, base, size));     /* starts before */
    TT_CHECK(!tee_range_within(0x1080, 0x81, base, size));  /* one too long */
    TT_CHECK(!tee_range_within(0x1101, 0, base, size));     /* empty, outside */
    /* A region that ends exactly at 2^32 (base + size overflows to 0). */
    TT_CHECK(tee_range_within(0xFFFFFFF0u, 16, 0xFFFFF000u, 0x1000));
    TT_CHECK(!tee_range_within(0xFFFFFFF0u, 17, 0xFFFFF000u, 0x1000));
}

static void test_wraparound_attack(void)
{
    /* addr + len wraps past 2^32 to a small number. The naive check is
     * fooled; the real one is not. */
    TT_CHECK(naive_within(APP_DATA_BASE, 0xFFFFF000u, APP_DATA_BASE,
                          APP_DATA_SIZE));
    TT_CHECK(!tee_range_within(APP_DATA_BASE, 0xFFFFF000u, APP_DATA_BASE,
                               APP_DATA_SIZE));
    TT_CHECK(!tee_app_can_read(APP_DATA_BASE, 0xFFFFF000u));
    TT_CHECK(!tee_app_can_read(APP_END - 4, 0xFFFFFFFFu));
}

static void test_app_read_policy(void)
{
    TT_CHECK(tee_app_can_read(APP_TEXT_BASE, 32));          /* rodata ok */
    TT_CHECK(tee_app_can_read(APP_DATA_BASE + 100, 32));
    TT_CHECK(tee_app_can_read(APP_TEXT_BASE, APP_END - APP_TEXT_BASE));
    TT_CHECK(!tee_app_can_read(VAULT_BASE, 32));
    TT_CHECK(!tee_app_can_read(MON_DATA_BASE, 4));
    TT_CHECK(!tee_app_can_read(MON_TEXT_BASE, 4));
    TT_CHECK(!tee_app_can_read(APP_TEXT_BASE - 4, 8));      /* straddles in */
    TT_CHECK(!tee_app_can_read(APP_END - 16, 32));          /* straddles out */
    TT_CHECK(!tee_app_can_read(0, 16));
}

static void test_app_write_policy(void)
{
    TT_CHECK(tee_app_can_write(APP_DATA_BASE, 32));
    TT_CHECK(tee_app_can_write(APP_END - 32, 32));
    /* The app may not write its own code, so the monitor must not do it
     * on the app's behalf either (W^X). */
    TT_CHECK(!tee_app_can_write(APP_TEXT_BASE, 32));
    TT_CHECK(!tee_app_can_write(APP_DATA_BASE - 16, 32));
    TT_CHECK(!tee_app_can_write(MON_DATA_BASE + MON_DATA_SIZE - 64, 32));
    TT_CHECK(!tee_app_can_write(VAULT_BASE, 32));
}

void tt_test_suite_uaccess(void)
{
    tt_test_suite("Monitor pointer validation (confused-deputy defence)");
    TT_RUN_TEST(test_range_within_edges);
    TT_RUN_TEST(test_wraparound_attack);
    TT_RUN_TEST(test_app_read_policy);
    TT_RUN_TEST(test_app_write_policy);
}
