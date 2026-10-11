/*
 * mem.h - freestanding replacements for <string.h> basics.
 */
#ifndef TT_MEM_H
#define TT_MEM_H

#include <stddef.h>
#include <stdint.h>

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
size_t strlen(const char *s);

#endif /* TT_MEM_H */
