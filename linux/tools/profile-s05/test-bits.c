// SPDX-License-Identifier: GPL-2.0-only
/* Executed on the guest CPU before the Zbs benchmark, in a separate boot. */
#include "bits.h"
#include <stdio.h>

int main(void)
{
	for (unsigned k=0;k<256;k++) {
		unsigned mask=k*0x01010101u;
		for (unsigned i=0;i<32;i++) {
			unsigned expected=mask|(1u<<i);
			if (with_bit(mask,i)!=expected || contains_bit(mask,i)!=((mask>>i)&1u))
				return 1;
		}
	}
	puts("S05_BITS_PASS");
	return 0;
}
