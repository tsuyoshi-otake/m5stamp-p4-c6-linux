/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef P4_SH_FAST_H
#define P4_SH_FAST_H

/* 0 = plain C. 1 = Zbs for explicitly selected P4 rev >= 3 builds only.
 * 2 = RV32IMAC shift, safe on both early and current P4 HP cores.
 * See ESP-IDF components/soc/project_include.cmake (ESP32P4_SELECTS_REV_LESS_V3). */
#ifndef SH_P4_BITS
#define SH_P4_BITS 0
#endif
#if SH_P4_BITS < 0 || SH_P4_BITS > 2
#error Unsupported SH_P4_BITS selection
#endif

#if SH_P4_BITS
/* BEXT and SRL use the low five bits of the register index; the upper
 * three select one of eight aligned words. No PIE state or custom CSRs. */
static inline int sh_bit(const unsigned *bits, unsigned char c)
{
#if defined(__riscv) && __riscv_xlen == 32
	unsigned result;
#if SH_P4_BITS == 1
	__asm__ (".option push\n\t.option arch, +zbs\n\t"
	         "bext %0, %1, %2\n\t.option pop"
	         : "=r" (result) : "r" (bits[c >> 5]), "r" ((unsigned)c));
	return (int)result;
#else
	__asm__ ("srl %0, %1, %2"
	         : "=r" (result) : "r" (bits[c >> 5]), "r" ((unsigned)c));
	return (int)(result & 1u);
#endif
#else
	/* Check both tables on non-RV32 hosts too. */
	return (int)((bits[c >> 5] >> (c & 31)) & 1u);
#endif
}

#define SH_BIT(ch) (1u << ((ch) & 31))
#define SH_SEP_LOW (SH_BIT(' ') | SH_BIT('&') | SH_BIT(';') | SH_BIT('<') | SH_BIT('>'))

/* Safe to copy literally when unquoted. Leave tilde to the full lexer,
 * which knows whether it is at the beginning of a word. NUL must stop. */
static inline int sh_plain(unsigned char c)
{
	static const unsigned special[8] = {
		[0] = SH_BIT(0) | SH_BIT('\t'),
		[1] = SH_SEP_LOW | SH_BIT('"') | SH_BIT('$') | SH_BIT('\'') |
		      SH_BIT('(') | SH_BIT(')') | SH_BIT('*') | SH_BIT('?'),
		[2] = SH_BIT('[') | SH_BIT('\\'),
		[3] = SH_BIT('`') | SH_BIT('|') | SH_BIT('~')
	};
	return !sh_bit(special, c);
}
#endif

/* A zero byte ends the input separately. */
static inline int sh_delimiter(unsigned char c)
{
#if SH_P4_BITS
	static const unsigned bits[8] = {
		[0] = SH_BIT('\t'),
		[1] = SH_SEP_LOW,
		[3] = SH_BIT('|')
	};
	return sh_bit(bits, c);
#else
	return c == ' ' || c == '\t' || c == '|' || c == '<' || c == '>' ||
	       c == '&' || c == ';';
#endif
}

#undef SH_BIT
#undef SH_SEP_LOW
#endif
