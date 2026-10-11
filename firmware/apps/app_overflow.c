/*
 * app_overflow.c - a classic stack buffer overflow in a packet parser,
 * caught by the compiler's stack protector (-fstack-protector-strong).
 *
 * parse_packet() trusts the length byte at the start of the packet and
 * copies that many bytes into a 16-byte stack buffer. A malicious packet
 * claims 28 bytes, overwriting the canary, the saved s0 register and the
 * saved return address. Before the function returns, the check the
 * compiler inserted sees the changed canary and calls __stack_chk_fail(),
 * which hands control to the monitor instead of to the attacker's return
 * address.
 */
#include <stdint.h>

#include "mem.h"
#include "tee_api.h"

/* Packet format: [length][payload ...] */
static const uint8_t good_packet[] = { 5, 'h', 'e', 'l', 'l', 'o' };

static uint8_t evil_packet[1 + 28];

/* noinline: otherwise the compiler merges this small function into
 * main(), the buffer becomes part of main's frame, and the overflow is
 * only detected when main returns. We want the check exactly where the
 * bug is, as it would be in a real parser. */
static __attribute__((noinline)) uint32_t parse_packet(const uint8_t *packet)
{
    uint8_t payload[16];
    uint32_t len = packet[0];   /* attacker-controlled */
    uint32_t sum = 0;
    uint32_t i;

    /* BUG (deliberate): no check that len <= sizeof payload. */
    memcpy(payload, packet + 1, len);

    for (i = 0; i < len && i < sizeof payload; i++) {
        sum += payload[i];
    }
    return sum;
}

int main(void)
{
    uint32_t i;

    tee_puts("[app_overflow] parsing a well-formed 5-byte packet... checksum ");
    tee_put_dec(parse_packet(good_packet));
    tee_puts("\n");

    /* 28 bytes of 0x41 ('A'): 16 fill the buffer, the next 12 land on
     * the canary, the saved s0 and the saved return address. */
    evil_packet[0] = 28;
    for (i = 1; i < sizeof evil_packet; i++) {
        evil_packet[i] = 0x41;
    }
    tee_puts("[app_overflow] parsing a malicious packet that claims 28 "
             "bytes for a 16-byte buffer...\n");
    parse_packet(evil_packet);

    tee_puts("[app_overflow] returned normally - the overflow went "
             "undetected!\n");
    return 1;
}
