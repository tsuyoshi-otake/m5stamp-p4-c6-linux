// SPDX-License-Identifier: GPL-2.0-only
/* Test-only lexer microbenchmark. One binary per SH_P4_BITS selection.
 * No command is executed. Run each binary in its own child process. */
#include "shell.h"
#include "rv.h"

const char *sh_getenv(const char *key)
{
	return !strcmp(key, "M5") ? "one two" : "";
}

void child_exec(void *unused)
{
	(void)unused;
	_exit(1);
}

static unsigned clock_us(void)
{
	long long ts[2];
	if (raw_call(__NR_clock_gettime64, 1, ts)) _exit(1);
	return (unsigned)ts[0] * 1000000U + (unsigned)ts[1] / 1000;
}

int main(void)
{
	struct pipeline p;
	static const char *const cases[] = {
		"echo OK", "ls /etc", "cat /etc/hostname", "/bin/uname -s",
		"echo abcdefghijklmnopABCDEFGHIJKLMNOP0123456789abcdefghijklmnopqrstuv",
		"echo \"$M5\" | grep two > /tmp/m5"
	};
	for (int r = 0; r < 6; ++r) {
		unsigned t = clock_us();
		for (int i = 0; i < 500; ++i)
			for (unsigned j = 0; j < sizeof(cases)/sizeof(*cases); ++j)
				if (parse(cases[j], &p, 0, 1) || p.n != (j == 5 ? 2 : 1))
					return 1;
		unsigned us = clock_us() - t;
		char msg[] = "MB_LEX 0 0 0000000000\n";
		msg[7] += SH_P4_BITS;
		msg[9] += r;
		for (int k = 20; k >= 11; k--) {
			msg[k] += us % 10;
			us /= 10;
		}
		if (write(1, msg, sizeof(msg)-1) != sizeof(msg)-1) return 1;
	}
	return 0;
}
