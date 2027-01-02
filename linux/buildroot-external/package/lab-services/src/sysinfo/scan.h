/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SYSINFO_SCAN_H
#define SYSINFO_SCAN_H
#include <stdint.h>
#include <stddef.h>

/* Count through the first newline, or return n. Never issue an unaligned
 * access or read past the supplied bytes, including at a page boundary. */
static inline size_t line_bytes(const unsigned char *p, size_t n)
{
	size_t i=0;
#if defined(INFO_ZBB) && INFO_ZBB && defined(__riscv) && __riscv_xlen==32
	typedef uint32_t word __attribute__((__may_alias__));
	while (i<n && ((uintptr_t)(p+i)&3))
		if (p[i++]=='\n') return i;
	while (n-i>=4) {
		uint32_t v=*(const word *)(p+i)^0x0a0a0a0au;
		/* ORC.B maps each nonmatching byte to 0xff. On little-endian
		 * RV32, ctz of its inverse locates the first matching lane. */
		__asm__(".option push\n\t.option arch,+zbb\n\torc.b %0,%0\n\t.option pop" : "+r"(v));
		if (~v) {
			unsigned bit;
			__asm__(".option push\n\t.option arch,+zbb\n\tctz %0,%1\n\t.option pop"
				: "=r"(bit) : "r"(~v));
			return i+1+(bit>>3);
		}
		i+=4;
	}
#endif
	while (i<n && p[i++]!='\n') {}
	return i;
}
#endif
