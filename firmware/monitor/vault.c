/*
 * vault.c - the key vault: the one secret this TEE protects.
 *
 * The key is placed in its own linker section, .vault, which the linker
 * script puts at VAULT_BASE - a 4 KiB region that PMP entry 2 makes
 * inaccessible to U-mode.
 *
 * Why a separate file? If the key were visible to the compiler where it
 * is used, the optimiser could legally copy its bytes into the code as
 * immediate operands (e.g. "li a1, 0x796e6974"). Monitor code is readable
 * from U-mode (see the PMP notes in monitor.c), so that would leak the key
 * into readable memory. Defining it in its own translation unit makes it
 * an opaque external object everywhere else: it can only be loaded from
 * the vault at run time.
 */
#include "demo_key.h"
#include "monitor.h"

const uint8_t tee_vault_key[VAULT_KEY_SIZE]
    __attribute__((section(".vault"))) = TT_DEMO_KEY_BYTES;
