// SPDX-License-Identifier: GPL-2.0-only
#include "info.h"
#include "scan.h"

/* Keep only spans into the latest kernel snapshot. READ_ALL returns the
 * newest complete records that fit, without consuming or clearing them. */
void recent(void)
{
	enum { READ_ALL=3, KEEP=15 };
	struct { uint16_t start, size; } line[KEEP];
	unsigned i=0, next=0, count=0;
	long n;
	do n=SC(__NR_syslog,READ_ALL,scratch,sizeof(scratch),0,0,0);
	while (n==-EINTR);
	if (n<=0 || (unsigned long)n>sizeof(scratch)) return;

	while (i<(unsigned)n) {
		/* Match BusyBox dmesg's default removal of leading <priority>. */
		while (i<(unsigned)n && scratch[i]=='<')
			while (i<(unsigned)n && scratch[i++]!='>') {}
		if (i==(unsigned)n) break;
		unsigned start=i;
		i+=line_bytes(scratch+i,(unsigned)n-i);
		line[next].start=start;
		line[next].size=i-start;
		if (++next==KEEP) next=0;
		if (count<KEEP) ++count;
	}
	if (count<KEEP) next=0;
	while (count) {
		unsigned start=line[next].start, size=line[next].size;
		emit(scratch+start,size);
		--count;
		if (!count && scratch[start+size-1]!='\n') out("\n");
		if (++next==KEEP) next=0;
	}
}
