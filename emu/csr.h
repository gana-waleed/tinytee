/*
 * csr.h - the Control and Status Register file.
 *
 * CSRs live in their own 4096-entry address space, reached only through
 * the csrr* instructions. The address itself encodes the access rules:
 *
 *   bits 11:10  0b11 = read-only; writing it is an illegal instruction
 *   bits  9:8   lowest privilege allowed (0 = U, 3 = M)
 *
 * so "U-mode touched an M-mode CSR" is a two-bit comparison.
 */
#ifndef TT_CSR_H
#define TT_CSR_H

#include <stdbool.h>
#include <stdint.h>

#include "cpu.h"

/* Read a CSR at the hart's current privilege. Returns false (the caller
 * raises an illegal-instruction exception) if the CSR does not exist or
 * the current mode may not access it. Reads have no side effects. */
bool tt_csr_read(tt_cpu_t *cpu, uint32_t addr, uint32_t *value);

/* Write a CSR. Returns false if it does not exist, is read-only, or is
 * too privileged. WARL fields are legalised silently. */
bool tt_csr_write(tt_cpu_t *cpu, uint32_t addr, uint32_t value);

#endif /* TT_CSR_H */
