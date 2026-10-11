/*
 * demo_key.h - the 32-byte key stored in the monitor's key vault.
 *
 * On a real device this key would be unique per chip, written once into
 * OTP / eFuses at manufacturing and never known to anyone. For the demo it
 * is a FIXED, PUBLISHED value - the ASCII text
 *
 *     "tinytee-demo-device-key-32bytes!"
 *
 * - so that a program on the host can compute the same HMAC and prove the
 * TEE's answer is right. It is not a secret; the point of the demo is that
 * the U-mode app cannot read it even though it is sitting in the same RAM.
 *
 * Used by firmware/monitor/vault.c and tools/host_mac.c.
 */
#ifndef TT_DEMO_KEY_H
#define TT_DEMO_KEY_H

#define TT_DEMO_KEY_SIZE 32

#define TT_DEMO_KEY_BYTES {                             \
    0x74, 0x69, 0x6e, 0x79, 0x74, 0x65, 0x65, 0x2d,     \
    0x64, 0x65, 0x6d, 0x6f, 0x2d, 0x64, 0x65, 0x76,     \
    0x69, 0x63, 0x65, 0x2d, 0x6b, 0x65, 0x79, 0x2d,     \
    0x33, 0x32, 0x62, 0x79, 0x74, 0x65, 0x73, 0x21      \
}

#endif /* TT_DEMO_KEY_H */
