/* SPDX-License-Identifier: GPL-2.0-only */
/* Run inside a guest compiled for the matching ISA, and as a host check. */
#include "fast.h"

static int reference(unsigned char c)
{
	static const char separators[] = " \t|<>&;";
	for (unsigned i = 0; i < sizeof(separators) - 1; i++)
		if ((unsigned char)separators[i] == c)
			return 1;
	return 0;
}

int main(void)
{
	for (unsigned i = 0; i < 256; i++) {
		if (sh_delimiter((unsigned char)i) != reference((unsigned char)i))
			return 1;
#if SH_P4_BITS
		static const char syntax[] = "'\"\\$`*?[()~";
		int plain = !reference((unsigned char)i);
		/* Include the closing NUL as a stop byte. */
		for (unsigned j = 0; j < sizeof(syntax); j++)
			if ((unsigned char)syntax[j] == i)
				plain = 0;
		if (sh_plain((unsigned char)i) != plain) return 2;
#endif
	}
	return 0;
}
