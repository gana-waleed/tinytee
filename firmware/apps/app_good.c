/*
 * app_good.c - a well-behaved app: uses the key without ever seeing it.
 *
 * It asks the monitor for HMAC-SHA256 tags over a few messages and prints
 * them. `make demo` computes the same tags on the host with the published
 * demo key and checks they match, which proves the TEE's crypto (FirmSeal's
 * SHA-256/HMAC compiled for RV32 and run on the emulator) is correct.
 */
#include "demo_messages.h"
#include "mem.h"
#include "tee_api.h"

static uint8_t pattern[DEMO_PATTERN_LEN]; /* in .bss: app data region */

/* Ask for the MAC of one message and print it. Returns false on error. */
static int mac_and_print(const char *label, const void *msg, uint32_t len)
{
    uint8_t tag[TEE_MAC_SIZE];
    int32_t rc = tee_mac(msg, len, tag);

    if (rc != TEE_OK) {
        tee_puts("[app_good] mac() failed with error ");
        tee_put_dec((uint32_t)-rc);
        tee_puts("\n");
        return 0;
    }
    tee_puts("[app_good] HMAC-SHA256(vault key, ");
    tee_puts(label);
    tee_puts(") = ");
    tee_put_hex_bytes(tag, sizeof tag);
    tee_puts("\n");
    return 1;
}

int main(void)
{
    uint32_t i;

    tee_puts("[app_good] running in U-mode; asking the monitor for MACs "
             "(the key never leaves the vault)\n");

    /* sizeof "literal" - 1 = its length without the terminating NUL. */
    if (!mac_and_print("\"" DEMO_MSG_1 "\"", DEMO_MSG_1,
                       sizeof DEMO_MSG_1 - 1) ||
        !mac_and_print("\"" DEMO_MSG_2 "\"", DEMO_MSG_2,
                       sizeof DEMO_MSG_2 - 1) ||
        !mac_and_print("\"\" (empty)", DEMO_MSG_3, 0)) {
        return 1;
    }

    for (i = 0; i < DEMO_PATTERN_LEN; i++) {
        pattern[i] = DEMO_PATTERN_BYTE(i);
    }
    if (!mac_and_print("1000-byte pattern", pattern, sizeof pattern)) {
        return 1;
    }
    tee_puts("[app_good] done\n");
    return 0;
}
