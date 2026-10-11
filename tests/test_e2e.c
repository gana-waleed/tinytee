/*
 * test_e2e.c - boot every TEE firmware image on the emulator and check
 * the outcome: exit code, the fault the monitor reported, and that the
 * vault key never shows up in the output. For app_good the MACs are
 * recomputed here with FirmSeal's crypto and the published demo key.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demo_key.h"
#include "demo_messages.h"
#include "elf.h"
#include "harness.h"
#include "hmac_sha256.h"
#include "pmp.h"

#define TT_E2E_MAX_STEPS 50000000u

static const char *tt_fw_dir;

/* Load build/firmware/tee_<app>.elf into a fresh machine and run it to
 * completion. Returns 0 if the image could not be loaded. */
static int run_image(const char *app, tt_machine_t *m)
{
    char path[512];
    static uint8_t image[1u << 20];
    size_t size;
    FILE *fp;
    tt_elf_info_t info;

    snprintf(path, sizeof path, "%s/tee_%s.elf", tt_fw_dir, app);
    fp = fopen(path, "rb");
    if (fp == NULL) {
        printf("      cannot open %s (run 'make firmware' first)\n", path);
        return 0;
    }
    size = fread(image, 1, sizeof image, fp);
    fclose(fp);

    tt_machine_init(m);
    if (tt_elf_load(image, size, &m->bus, &info) != TT_ELF_OK) {
        printf("      %s rejected by the ELF loader\n", path);
        tt_machine_free(m);
        return 0;
    }
    tt_cpu_reset(&m->cpu, &m->bus, info.entry);
    tt_cpu_run(&m->cpu, TT_E2E_MAX_STEPS);
    return 1;
}

static void hex(const uint8_t *p, size_t n, char *out)
{
    size_t i;

    for (i = 0; i < n; i++) {
        sprintf(out + 2 * i, "%02x", p[i]);
    }
}

/* Neither the key's text nor its hex encoding may ever be printed. */
static void check_key_not_leaked(const tt_machine_t *m)
{
    static const uint8_t key[TT_DEMO_KEY_SIZE] = TT_DEMO_KEY_BYTES;
    char key_hex[2 * TT_DEMO_KEY_SIZE + 1];

    hex(key, 8, key_hex); /* even the first 8 bytes would be a leak */
    TT_CHECK(strstr(m->console, key_hex) == NULL);
    TT_CHECK(strstr(m->console, "tinytee-demo-device-key") == NULL);
}

typedef struct {
    const char *app;
    int exit_code;
    const char *must[3];   /* substrings that must appear (NULL = unused) */
    const char *must_not;  /* substring that must not appear */
} tt_e2e_case_t;

static void run_case(const tt_e2e_case_t *c)
{
    tt_machine_t m;
    unsigned i;

    if (!run_image(c->app, &m)) {
        TT_CHECK(0);
        return;
    }
    if (!m.bus.halted || m.bus.exit_code != c->exit_code) {
        printf("      %s: halted=%d exit=%d, console:\n%s\n", c->app,
               (int)m.bus.halted, m.bus.exit_code, m.console);
    }
    TT_CHECK(m.bus.halted);
    TT_CHECK_EQ(m.bus.exit_code, c->exit_code);
    for (i = 0; i < 3; i++) {
        if (c->must[i] != NULL) {
            if (strstr(m.console, c->must[i]) == NULL) {
                printf("      %s: missing \"%s\"\n", c->app, c->must[i]);
            }
            TT_CHECK(strstr(m.console, c->must[i]) != NULL);
        }
    }
    TT_CHECK(strstr(m.console, c->must_not) == NULL);
    /* After any run the monitor-code entry must still be locked. */
    TT_CHECK(m.cpu.pmp.cfg[0] & PMP_L);
    check_key_not_leaked(&m);
    tt_machine_free(&m);
}

static void test_app_good_macs_match_host(void)
{
    static const uint8_t key[TT_DEMO_KEY_SIZE] = TT_DEMO_KEY_BYTES;
    static const char *const msgs[3] = { DEMO_MSG_1, DEMO_MSG_2, DEMO_MSG_3 };
    static const char *const labels[3] = {
        "\"" DEMO_MSG_1 "\"", "\"" DEMO_MSG_2 "\"", "\"\" (empty)"
    };
    uint8_t pattern[DEMO_PATTERN_LEN];
    uint8_t mac[FS_HMAC_SHA256_SIZE];
    char line[256], mac_hex[2 * FS_HMAC_SHA256_SIZE + 1];
    tt_machine_t m;
    unsigned i;

    if (!run_image("app_good", &m)) {
        TT_CHECK(0);
        return;
    }
    TT_CHECK(m.bus.halted);
    TT_CHECK_EQ(m.bus.exit_code, 0);
    for (i = 0; i < 3; i++) {
        fs_hmac_sha256(key, sizeof key, (const uint8_t *)msgs[i],
                       strlen(msgs[i]), mac);
        hex(mac, sizeof mac, mac_hex);
        snprintf(line, sizeof line, "HMAC-SHA256(vault key, %s) = %s",
                 labels[i], mac_hex);
        TT_CHECK(strstr(m.console, line) != NULL);
    }
    for (i = 0; i < DEMO_PATTERN_LEN; i++) {
        pattern[i] = DEMO_PATTERN_BYTE(i);
    }
    fs_hmac_sha256(key, sizeof key, pattern, sizeof pattern, mac);
    hex(mac, sizeof mac, mac_hex);
    snprintf(line, sizeof line, "1000-byte pattern) = %s", mac_hex);
    TT_CHECK(strstr(m.console, line) != NULL);
    TT_CHECK(strstr(m.console, "write ignored, entry still locked") != NULL);
    check_key_not_leaked(&m);
    tt_machine_free(&m);
}

static void test_isolation_scenarios(void)
{
    static const tt_e2e_case_t cases[] = {
        { "app_curious", 100,
          { "load access fault", "address = 0x8000c000 (KEY VAULT)", NULL },
          "attack WORKED" },
        { "app_curious_monitor_data", 100,
          { "load access fault", "(monitor data/stack)", NULL },
          "attack WORKED" },
        { "app_curious_monitor_code", 100,
          { "store access fault", "address = 0x80000000 (monitor code)", NULL },
          "attack WORKED" },
        { "app_curious_uart", 100,
          { "store access fault", "address = 0x10000000 (UART registers)", NULL },
          "attack WORKED" },
        { "app_curious_exec_data", 100,
          { "instruction access fault", "(app data/stack)", NULL },
          "attack WORKED" },
        { "app_curious_pmp_csr", 100,
          { "illegal instruction", "insn    = 0x3a001073", NULL },
          "attack WORKED" },
        { "app_confused_deputy", 0,
          { "6 of 6 malicious requests rejected", "honest mac(\"hello\") -> ok",
            "rejected source buffer [0x8000c000" },
          "ACCEPTED" },
        { "app_overflow", 101,
          { "checksum 532", "STACK SMASHING DETECTED", NULL },
          "returned normally" },
        { "app_hog", 102,
          { "entering an infinite loop", "WATCHDOG", NULL },
          "app exited" },
    };
    size_t i;

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        run_case(&cases[i]);
    }
}

void tt_test_suite_e2e(const char *firmware_dir)
{
    tt_fw_dir = firmware_dir;
    tt_test_suite("End-to-end: TEE firmware images on the emulator");
    TT_RUN_TEST(test_app_good_macs_match_host);
    TT_RUN_TEST(test_isolation_scenarios);
}
