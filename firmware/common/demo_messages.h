/*
 * demo_messages.h - the messages app_good asks the TEE to authenticate.
 *
 * Shared with the host so tools/host_mac.c and the end-to-end test can
 * compute the expected HMACs independently of the emulated firmware.
 */
#ifndef TT_DEMO_MESSAGES_H
#define TT_DEMO_MESSAGES_H

#define DEMO_MSG_1 "hello from U-mode"
#define DEMO_MSG_2 "firmware v1.0.0 measurement"
#define DEMO_MSG_3 "" /* edge case: the empty message */

/* A longer message (16 SHA-256 blocks) built at run time in app data. */
#define DEMO_PATTERN_LEN 1000u
#define DEMO_PATTERN_BYTE(i) ((uint8_t)((i) * 7u + 3u))

#endif /* TT_DEMO_MESSAGES_H */
