/* SPDX-License-Identifier: GPL-2.0-only */
/* Linux RV32 uses the time64 ABI. Keep the same negative errno convention
 * in native process tests. The kernel's signal set is exactly 64 bits. */
#ifdef RESPAWN_RV32
#include <asm/errno.h>
#include <asm/signal.h>
#include <asm/siginfo.h>
#include <asm/unistd.h>
#include <linux/fcntl.h>
#include <linux/limits.h>
#include <linux/wait.h>

extern long raw_call(long number, ...);
#define call(name, ...) raw_call(__NR_##name, __VA_ARGS__)
#else
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static long checked(long result) { return result < 0 ? -errno : result; }
#define call(name, ...) checked(syscall(SYS_##name, __VA_ARGS__))
#endif

typedef unsigned long long mask_t;
#define BIT(sig) (1ULL << ((sig) - 1))

static int reset_signal(int sig)
{
	struct sigaction action = { .sa_handler = SIG_DFL };
#ifdef RESPAWN_RV32
	return call(rt_sigaction, sig, &action, 0, sizeof(mask_t));
#else
	return sigaction(sig, &action, NULL);
#endif
}

static int wait_signal(mask_t mask, const long long *timeout)
{
	int sig;
	do {
#ifdef RESPAWN_RV32
		sig = call(rt_sigtimedwait_time64, &mask, 0, timeout, sizeof(mask));
#else
		sig = call(rt_sigtimedwait, &mask, 0, timeout, sizeof(mask));
#endif
	} while (sig == -EINTR);
	return sig;
}
