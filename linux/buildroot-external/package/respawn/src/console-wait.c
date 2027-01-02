// SPDX-License-Identifier: GPL-2.0-only
/* init has opened the controlling tty. Leave every byte in the input
 * queue for the real login shell, including the key that woke us. */
#include <asm/termbits.h>
#include <asm/ioctls.h>
#include <asm/poll.h>
#include <asm/errno.h>

#ifndef CONSOLE_SHELL
#define CONSOLE_SHELL "/bin/sh"
#endif

#ifdef CONSOLE_RV32
/* Raw syscalls return negative errno. Only the blocking wait needs it. */
extern int tty_ioctl(int, unsigned, struct termios *);
extern int tty_write(int, const char *, unsigned);
extern int tty_execve(const char *, char *const *, char *const *);
extern int tty_ppoll(struct pollfd *, int, void *, void *, int);
extern int tty_probe(int, const char *, int);
extern int tty_delay(int, int, const long long *, void *);
static int wait_key(struct pollfd *fd)
{
	return tty_ppoll(fd, 1, 0, 0, 0);
}
static void backoff(void)
{
	const long long delay[2] = {1, 0};
	tty_delay(1, 0, delay, 0); /* CLOCK_MONOTONIC */
}
#else
/* Exercise the same terminal transitions on a Linux host PTY. */
#include <errno.h>
#include <unistd.h>
#include <sys/syscall.h>
#define tty_ioctl(fd, request, arg) syscall(SYS_ioctl, fd, request, arg)
static int tty_write(int fd, const char *buf, unsigned size)
{
	ssize_t n = write(fd, buf, size);
	return n < 0 ? -errno : (int)n;
}
#define tty_execve execve
static int wait_key(struct pollfd *fd)
{
	return syscall(SYS_ppoll, fd, 1, 0, 0, 0) < 0 ? -errno : 1;
}
static void backoff(void) { sleep(1); }
#endif

/* Finish short writes, but keep the console usable if output fails. */
static void message(int fd, const char *buf, unsigned size)
{
	while (size) {
		int n = tty_write(fd, buf, size);
		if (n == -EINTR)
			continue;
		if (n <= 0)
			return;
		buf += n;
		size -= n;
	}
}

static void wait_for_input(void)
{
	static const char ready[] = "\nM5 console ready - type a command or press Enter\n";
	struct pollfd fd = { .fd = 0, .events = POLLIN };
	struct termios term;

	/* A non-tty or an unsupported operation falls back to the usual shell. */
	if (tty_ioctl(0, TCGETS, &term) < 0)
		return;
	tcflag_t flags = term.c_lflag;
	cc_t min = term.c_cc[VMIN], time = term.c_cc[VTIME];
	term.c_lflag &= ~(ICANON | ECHO | ECHONL | ISIG);
	term.c_cc[VMIN] = 1;
	term.c_cc[VTIME] = 0;
	if (tty_ioctl(0, TCSETS, &term) < 0)
		return;
	message(1, ready, sizeof(ready) - 1);
	while (wait_key(&fd) == -EINTR)
		;
	term.c_lflag = flags;
	term.c_cc[VMIN] = min;
	term.c_cc[VTIME] = time;
	/* TCSETS, never TCSETSF: keep the first key and any pasted bytes. */
	tty_ioctl(0, TCSETS, &term);
}

int main(int argc, char **argv, char **envp)
{
	char *shell[] = {"-/bin/sh", 0};
	static const char error[] = "console-wait: cannot start /bin/sh\n";

	(void)argc;
	(void)argv;
	wait_for_input();
#ifdef CONSOLE_RV32
	/* Only local consoles opt in. Run the same login profile once, then
	 * replace hush. The marker is in RAM and disappears on reboot. */
	if (!tty_probe(-100, "/run/m5sh", 0)) {
		char *script = "PS1='# '; export PS1; . /etc/profile; exec /usr/bin/m5sh";
#ifdef M5SH_BENCH
		if (!tty_probe(-100, "/run/m5sh-c", 0))
			script = "PS1='# '; export PS1; . /etc/profile; exec /usr/bin/m5sh-c";
#endif
		char *login[] = {"sh", "-c", script, 0};
		if (!tty_probe(-100, "/usr/bin/m5sh", 1))
			tty_execve(CONSOLE_SHELL, login, envp);
	}
#endif
	tty_execve(CONSOLE_SHELL, shell, envp);
	message(2, error, sizeof(error) - 1);
	backoff(); /* Avoid a tight init respawn loop on low memory. */
	return 127;
}
