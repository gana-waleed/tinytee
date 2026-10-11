/*
 * host_mac.c - compute the demo HMACs on the host (x86-64, Linux).
 *
 *   host_mac "message"         HMAC-SHA256(demo key, message)
 *   host_mac --pattern         HMAC-SHA256(demo key, the 1000-byte pattern)
 *
 * Uses the same published demo key as the TEE's vault and the same
 * FirmSeal crypto sources, compiled natively. If the hex printed here
 * equals what app_good got from the monitor, the whole chain - RV32
 * compilation, the emulator's ISA implementation, the monitor's pointer
 * handling - produced the right answer.
 */
#include <stdio.h>
#include <string.h>

#include "demo_key.h"
#include "demo_messages.h"
#include "hmac_sha256.h"

int main(int argc, char **argv)
{
    static const uint8_t key[TT_DEMO_KEY_SIZE] = TT_DEMO_KEY_BYTES;
    uint8_t pattern[DEMO_PATTERN_LEN];
    uint8_t mac[FS_HMAC_SHA256_SIZE];
    const uint8_t *msg;
    size_t len, i;

    if (argc != 2) {
        fprintf(stderr, "usage: host_mac \"message\" | --pattern\n");
        return 2;
    }
    if (strcmp(argv[1], "--pattern") == 0) {
        for (i = 0; i < DEMO_PATTERN_LEN; i++) {
            pattern[i] = DEMO_PATTERN_BYTE(i);
        }
        msg = pattern;
        len = DEMO_PATTERN_LEN;
    } else {
        msg = (const uint8_t *)argv[1];
        len = strlen(argv[1]);
    }
    fs_hmac_sha256(key, sizeof key, msg, len, mac);
    for (i = 0; i < sizeof mac; i++) {
        printf("%02x", mac[i]);
    }
    printf("\n");
    return 0;
}
