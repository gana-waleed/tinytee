/*
 * mem.c - the three C library functions bare-metal code cannot avoid.
 *
 * Even with -ffreestanding the compiler may emit calls to memcpy and
 * memset on its own (to copy or clear a struct, or a large array), so
 * every freestanding program has to provide them. Linked into both the
 * monitor and the apps.
 *
 * Deliberately byte-at-a-time: small and obviously correct beats fast
 * here. This file is compiled with -ffreestanding, which stops the
 * compiler from "optimising" these loops back into calls to themselves.
 */
#include "mem.h"

void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;

    while (n-- > 0) {
        *d++ = *s++;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = dst;

    while (n-- > 0) {
        *d++ = (uint8_t)c;
    }
    return dst;
}

size_t strlen(const char *s)
{
    size_t n = 0;

    while (s[n] != '\0') {
        n++;
    }
    return n;
}
