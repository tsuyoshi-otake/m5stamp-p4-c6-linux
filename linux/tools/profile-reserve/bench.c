// SPDX-License-Identifier: GPL-2.0-only
/* Test-only RV32 guest. Keep compiler and ISA identical across algorithms. */
#include "rv.h"
#include <stdbool.h>
#define BITS_PER_LONG 32U
#define READ_ONCE(x) (*(volatile unsigned long *)&(x))
#define __ffs(x) __builtin_ctzl(x)
#define __fls(x) (31U - __builtin_clzl(x))

static unsigned next(const unsigned long *bits, unsigned n, unsigned pos, unsigned inv)
{
	while (pos < n) {
		unsigned w = (READ_ONCE(bits[pos/32]) ^ inv) & (~0U << (pos%32));
		if (w) {
			unsigned end = (pos & ~31U) + __ffs(w);
			return end < n ? end : n;
		}
		pos = (pos | 31U) + 1;
	}
	return n;
}
#define find_next_bit(a,n,p) next(a,n,p,0)
#define find_next_zero_bit(a,n,p) next(a,n,p,~0U)
#include "gate.h"
static unsigned long map[2][48];

static int check_pool(unsigned size)
{
#if MODE == 0
	unsigned first = 0, second = 0;
	for (int i = 0; i < 2; ++i) {
		unsigned n = i ? 1536 : 1024;
		for (unsigned s = 0, e; s < n; s = e) {
			s = find_next_zero_bit(map[i], n, s);
			if (s >= n) break;
			e = find_next_bit(map[i], n, s);
			if (e-s > first) {
				second = first;
				first = e-s;
			} else if (e-s > second) second = e-s;
		}
	}
	return second >= 300 || (first >= 300 && ((first-300)<<12) >= size);
#else
	bool seen = false;
	return reserve_chunk(map[0], 1024, 12, 300*4096, size, &seen) ||
	       reserve_chunk(map[1], 1536, 12, 300*4096, size, &seen);
#endif
}

static unsigned stamp(unsigned id)
{
	long long ts[2];
	if (raw_call(__NR_clock_gettime64, id, ts)) _exit(2);
	return ts[0]*1000000u + ts[1]/1000u;
}

static char *num(char *p, unsigned v)
{
	if (v >= 10) p = num(p,v/10);
	*p++ = '0'+v%10;
	return p;
}

int main(void)
{
	for (unsigned scenario = 0; scenario < 3; ++scenario) {
		for (int i=0; i<2; ++i)
			for (int j=0; j<48; ++j)
				map[i][j] = scenario == 0 ? 0 :
					(scenario == 1 && i && j >= 32 ? 0 : 0x01010101UL);
		/* Last occupied bit is 1016. The 519-page tail leaves 219 pages beyond the reserve. */
		unsigned wall=stamp(1), cpu=stamp(2), sum=0;
		for (unsigned k=0; k<128; ++k)
			sum += check_pool(8192*(k+1));
		cpu=stamp(2)-cpu;
		wall=stamp(1)-wall;
		if (sum != (scenario == 0 ? 128 : scenario == 1 ? 109 : 0)) return 3;
		char buf[80]="RV 0 digest ";
		buf[3] += MODE;
		char *p=num(buf+12,scenario);
		*p++=' '; p=num(p,cpu);
		*p++=' '; p=num(p,wall);
		*p++=' '; p=num(p,sum);
		*p++='\n';
		if (write(1,buf,p-buf) != p-buf) return 4;
	}
	return 0;
}
