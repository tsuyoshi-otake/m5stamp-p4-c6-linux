// SPDX-License-Identifier: GPL-2.0-only
/* Real PTYs, no login shell, no system-wide signals or log traffic. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include "watch-io.h"

static char *paths[2];
static int failed;
static int test_open(const char *name, int flags)
{
	if (!strcmp("/dev/port0", name)) name = paths[0];
	else if (!strcmp("/dev/port1", name)) name = paths[1];
	if (!name) { errno = ENODEV; return -1; }
	return open(name, flags);
}
static int test_exec(const char *path, char *const argv[], char *const envp[])
{
	assert(!strcmp(path, "/bin/sh"));
	if (failed) return -1;
	return execve("/proc/self/exe", argv, envp);
}

#define main unused_init
#define open test_open
#define execve test_exec
#define socket(domain, type, protocol) (-1)
#include "init.c"
#undef socket
#undef main
#undef execve
#undef open

static int masters[2], slaves[2];
static struct termios saved[2];

static void pair(int n)
{
	int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
	assert(master >= 0 && !grantpt(master) && !unlockpt(master));
	paths[n] = strdup(ptsname(master));
	int slave = open(paths[n], O_RDWR | O_NOCTTY | O_CLOEXEC);
	assert(slave >= 0 && !tcgetattr(slave, saved + n));
	saved[n].c_cc[VMIN] = 3;
	saved[n].c_cc[VTIME] = 7;
	assert(!tcsetattr(slave, TCSANOW, saved + n));
	masters[n] = master;
	slaves[n] = slave;
}

static unsigned fds(void)
{
	unsigned open_count = 0;
	for (int i = 3; i < 128; ++i)
		if (fcntl(i, F_GETFD) >= 0) ++open_count;
	return open_count;
}

static void expect(int fd, const char *token)
{
	char buf[512];
	for (size_t n = 0; n < sizeof(buf)-1; ++n) {
		assert(read(fd, buf+n, 1) == 1);
		buf[n+1] = 0;
		if (strstr(buf, token)) return;
	}
	abort();
}

static void pump(struct table *t)
{
	int sig = wait_jobs(t, now_ms() + 3, 0);
	assert(sig == SIGCHLD || (sig < 0 && (errno == EAGAIN || errno == EINTR)));
	assert(!reap(t)); /* Console backoff must never stall an unrelated job. */
}

static void finish_login(struct table *t, int n)
{
	const uint64_t deadline = now_ms() + 2500;
	while (t->jobs[n].pid) {
		assert(now_ms() < deadline);
		pump(t);
	}
	assert(t->consoles[n].retry > now_ms());
	t->consoles[n].retry = 0; /* Skip the real one-second delay in the stress loop. */
}

static void check_restored(int n)
{
	struct termios observed = {0};
	assert(!tcgetattr(slaves[n], &observed));
	assert(observed.c_cc[VMIN] == 3 && observed.c_cc[VTIME] == 7);
	assert((observed.c_lflag & (ICANON | ECHO | ISIG)) == (ICANON | ECHO | ISIG));
}

static const char both[] = "port0::askfirst:-/bin/sh\nport1::askfirst:-/bin/sh\n";

int main(int argc, char **argv, char **envp)
{
	if (!strcmp(argv[0], "-/bin/sh")) {
		assert(argc == 1 && !fds());
		alarm(3);
		assert(getsid(0) == getpid() && tcgetpgrp(0) == getpid());
		assert(!(fcntl(0, F_GETFL) & O_NONBLOCK));
		sigset_t mask;
		assert(!sigprocmask(SIG_SETMASK, NULL, &mask) && !sigismember(&mask, SIGINT));
		assert(!write_all(1, "started\n"));
		for (const char *p = "xyz\n"; *p; ++p) assert(getchar() == *p);
		assert(!write_all(1, "success\n"));
		return 0;
	}
	alarm(20);
	assert(!set_mask(EVENTS) && !catch_events());
	environment(envp);
	pair(0); pair(1);
	unsigned baseline = fds();
	struct table table;
	assert(!write_text("tab", both) && !load(&table, "tab") && table.nc == 2);
	assert(!supervise(&table));
	pump(&table);
	assert(fds() == baseline + 2);
	const char *ready = "M5 console ready - type a command or press Enter";
	expect(masters[0], ready); expect(masters[1], ready);
	assert(!write_text("bad", "port0::askfirst:-/bin/sh\nport0::askfirst:-/bin/sh\n"));
	assert(reload(&table, "bad") && fds() == baseline + 2);
	/* Signals already pending before ppoll, including an unrelated exit. */
	assert(!kill(getpid(), SIGHUP));
	assert(wait_jobs(&table, now_ms()+500, 0) == SIGHUP);
	assert(!reload(&table, "tab"));
	pid_t pid = fork();
	assert(pid >= 0);
	if (!pid) _exit(0);
	siginfo_t info = {0};
	assert(!waitid(P_PID, pid, &info, WEXITED | WNOWAIT));
	assert(wait_jobs(&table, now_ms()+500, 0) == SIGCHLD);
	assert(!reap(&table));
	assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);

	for (int step = 0; step < 100; ++step) {
		assert(fds() == baseline + 2 && !table.jobs[0].pid && !table.jobs[1].pid);
		assert(!write_all(masters[0], "x") && !write_all(masters[1], "xyz\r"));
		while (!table.jobs[0].pid || (!table.jobs[1].pid && !table.consoles[1].retry))
			pump(&table);
		expect(masters[0], "started");
		assert(!reload(&table, "tab"));
		assert(!write_all(masters[0], "yz\n"));
		expect(masters[0], "success");
		expect(masters[1], "success");
		for (int n = 0; n < 2; ++n) {
			finish_login(&table, n);
			check_restored(n);
		}
		assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
		pump(&table);
		expect(masters[0], ready); expect(masters[1], ready);
	}
	/* Ctrl-C reaches the child with a controlling tty and default SIGINT. */
	assert(!write_all(masters[0], "x"));
	while (!table.jobs[0].pid && !table.consoles[0].retry) pump(&table);
	expect(masters[0], "started");
	assert(!write_all(masters[0], "\003"));
	finish_login(&table, 0);
	pump(&table);
	expect(masters[0], ready);
	/* An exec failure and a disconnected port cannot produce a spin loop. */
	failed = 1;
	assert(!write_all(masters[0], "x"));
	while (!table.jobs[0].pid && !table.consoles[0].retry) pump(&table);
	finish_login(&table, 0);
	failed = 0;
	assert(!tcflush(slaves[0], TCIFLUSH));
	pump(&table);
	expect(masters[0], ready);
	free(paths[0]);
	paths[0] = NULL;
	close(masters[0]);
	while (!table.consoles[0].retry) pump(&table);
	table.consoles[0].retry = 0;
	pump(&table);
	assert(table.consoles[0].retry > now_ms() && table.consoles[1].fd >= 0);
	assert(!write_all(masters[1], "xyz\n"));
	while (!table.jobs[1].pid && !table.consoles[1].retry) pump(&table);
	expect(masters[1], "success");
	finish_login(&table, 1);
	pump(&table);
	assert(!write_text("empty", "::once:/proc/self/exe\n") && !reload(&table, "empty"));
	assert(table.nc == 0 && fds() == baseline-1);
	check_restored(1);
	free(paths[1]);
	puts("PASS: 100 dual-PTY logins, child isolation, reload, HUP, Ctrl-C, exec failure");
	return 0;
}
