/*
 * app_bench.c - CPU-bound workload for measuring emulation speed.
 *
 * Hashes a 4 KiB buffer with SHA-256 (FirmSeal's implementation, compiled
 * into the app) BENCH_ROUNDS times, in U-mode with PMP fully configured,
 * so every fetch, load and store goes through the PMP check.
 */
#include <stdint.h>

#include "sha256.h"
#include "tee_api.h"

#ifndef BENCH_ROUNDS
#define BENCH_ROUNDS 300u
#endif

static uint8_t buffer[4096];

int main(void)
{
    uint8_t digest[FS_SHA256_DIGEST_SIZE];
    uint32_t i;

    for (i = 0; i < sizeof buffer; i++) {
        buffer[i] = (uint8_t)i;
    }
    for (i = 0; i < BENCH_ROUNDS; i++) {
        fs_sha256(buffer, sizeof buffer, digest);
        buffer[0] = digest[0]; /* chain the rounds so none can be skipped */
    }
    tee_puts("[app_bench] ");
    tee_put_dec(BENCH_ROUNDS);
    tee_puts(" x SHA-256(4 KiB) done, last digest ");
    tee_put_hex_bytes(digest, 8);
    tee_puts("...\n");
    return 0;
}
