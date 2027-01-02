// SPDX-License-Identifier: GPL-2.0-only
#include "scan.h"

/* Compare every offset and byte position, including no match and zero length. */
int main(void)
{
	unsigned char b[72] __attribute__((aligned(8)));
	for (unsigned i=0;i<sizeof(b);i++) b[i]=i&1 ? 0x0b : 0x80;
	for (unsigned off=0;off<4;off++)
		for (unsigned n=0;n<=64;n++)
			for (unsigned j=0;j<=n;j++) {
				unsigned char old=b[off+j];
				b[off+j]='\n';
				if (line_bytes(b+off,n)!=(j==n ? n : j+1)) return 1;
				b[off+j]=old;
			}
	return 0;
}
