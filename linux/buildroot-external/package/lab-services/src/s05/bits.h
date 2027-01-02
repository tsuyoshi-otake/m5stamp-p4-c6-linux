/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef S05_BITS_H
#define S05_BITS_H
/* Both uses are bounded by the length of a fixed table (<32). */
static inline unsigned contains_bit(unsigned mask, unsigned index)
{
#if defined(S05_ZBS) && S05_ZBS && defined(__riscv) && __riscv_xlen == 32
	unsigned bit;
	__asm__(".option push\n\t.option arch, +zbs\n\tbext %0,%1,%2\n\t.option pop"
		: "=r"(bit) : "r"(mask), "r"(index));
	return bit;
#else
	return (mask>>index)&1u;
#endif
}
static inline unsigned with_bit(unsigned mask, unsigned index)
{
#if defined(S05_ZBS) && S05_ZBS && defined(__riscv) && __riscv_xlen == 32
	__asm__(".option push\n\t.option arch, +zbs\n\tbset %0,%0,%1\n\t.option pop"
		: "+r"(mask) : "r"(index));
	return mask;
#else
	return mask | (1u<<index);
#endif
}
#endif
