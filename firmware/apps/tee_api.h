/*
 * tee_api.h - what an untrusted app can ask of the secure monitor.
 *
 * These are thin wrappers around `ecall`; the real work (and every
 * security check) happens in M-mode, in firmware/monitor/syscalls.c.
 */
#ifndef TT_TEE_API_H
#define TT_TEE_API_H

#include <stdint.h>

#include "tee_abi.h"

/* print(buf, len): returns TEE_OK or TEE_ERR_BAD_POINTER. */
int32_t tee_print(const void *buf, uint32_t len);

/* exit(code): ends the app, never returns. */
void tee_exit(uint32_t code) __attribute__((noreturn));

/* mac(msg, len, out): out = HMAC-SHA256(vault key, msg[0..len)).
 * The app gets the MAC but never the key. */
int32_t tee_mac(const void *msg, uint32_t len, uint8_t out[TEE_MAC_SIZE]);

/* Convenience printing built on tee_print(). */
void tee_puts(const char *s);
void tee_put_hex32(uint32_t v);
void tee_put_dec(uint32_t v);
void tee_put_hex_bytes(const uint8_t *p, uint32_t n);

/* Raw ecall, for the deliberately misbehaving demo apps. */
uint32_t tee_ecall(uint32_t service, uint32_t a0, uint32_t a1, uint32_t a2);

#endif /* TT_TEE_API_H */
