/*
 * app_confused_deputy.c - tries to trick the monitor into misusing ITS
 * privileges on the app's behalf.
 *
 * The app cannot read the vault itself (PMP), but the monitor can. So the
 * app passes the monitor pointers to memory the app may not touch and
 * hopes the monitor uses them without checking. Every request below must
 * come back TEE_ERR_BAD_POINTER. Exit code 0 means all were rejected.
 */
#include <stdint.h>

#include "layout.h"
#include "tee_api.h"

static const char hello[] = "hello";
static uint8_t tag[TEE_MAC_SIZE]; /* a legitimate output buffer */

static unsigned attempts;
static unsigned rejected;

static void announce(const char *what)
{
    tee_puts("[app_confused_deputy] ");
    tee_puts(what);
    tee_puts("\n");
}

static void verdict(int32_t rc)
{
    attempts++;
    if (rc == TEE_ERR_BAD_POINTER) {
        rejected++;
        tee_puts("[app_confused_deputy]   -> rejected (TEE_ERR_BAD_POINTER)\n");
    } else {
        tee_puts("[app_confused_deputy]   -> ACCEPTED: the monitor is a "
                 "confused deputy!\n");
    }
}

static uint32_t addr(const void *p)
{
    return (uint32_t)(uintptr_t)p;
}

int main(void)
{
    int32_t rc;

    announce("print(key vault, 32): make the monitor print the key");
    verdict(tee_print((const void *)VAULT_BASE, 32));

    announce("mac(msg = key vault): make the monitor MAC its own key");
    verdict(tee_mac((const void *)VAULT_BASE, 32, tag));

    announce("mac(out = monitor stack): make the monitor overwrite its stack");
    verdict(tee_mac(hello, 5, (uint8_t *)(MON_DATA_BASE + MON_DATA_SIZE - 64)));

    announce("mac(out = app code): make the monitor bypass the app's W^X");
    verdict(tee_mac(hello, 5, (uint8_t *)APP_TEXT_BASE));

    announce("mac(msg straddles the end of app memory)");
    verdict(tee_mac((const void *)(APP_END - 16), 32, tag));

    announce("mac(len = 0xfffff000): addr + len wraps around 2^32");
    verdict((int32_t)tee_ecall(TEE_SYS_MAC, APP_DATA_BASE, 0xFFFFF000u,
                               addr(tag)));

    /* The service still works for honest requests. */
    rc = tee_mac(hello, 5, tag);
    tee_puts("[app_confused_deputy] honest mac(\"hello\") -> ");
    tee_puts(rc == TEE_OK ? "ok, tag " : "FAILED");
    if (rc == TEE_OK) {
        tee_put_hex_bytes(tag, 8);
        tee_puts("...");
    }
    tee_puts("\n[app_confused_deputy] ");
    tee_put_dec(rejected);
    tee_puts(" of ");
    tee_put_dec(attempts);
    tee_puts(" malicious requests rejected\n");
    return (rejected == attempts && rc == TEE_OK) ? 0 : 1;
}
