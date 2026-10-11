/*
 * test_main.c - runs every test suite and reports the totals.
 *
 *   tinytee_tests [firmware-dir]     (default: build/firmware)
 */
#include <stdio.h>

#include "harness.h"

int main(int argc, char **argv)
{
    const char *fw_dir = (argc > 1) ? argv[1] : "build/firmware";

    printf("TinyTEE unit tests\n");
    printf("==================\n");

    tt_test_suite_exec();
    tt_test_suite_csr_trap();
    tt_test_suite_pmp();
    tt_test_suite_elf();
    tt_test_suite_uaccess();
    tt_test_suite_e2e(fw_dir);

    return tt_test_summary();
}
