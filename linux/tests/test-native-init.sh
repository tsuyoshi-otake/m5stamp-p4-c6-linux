#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# All child commands below re-exec the private test binary. Intercept every
# reboot, broadcast, sync and log request. Never run host init or rcS.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
cat > test.c <<'C'
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

static int as_init;
static int allowed;
static int logged;
static int signals[4], nsignals;
static int mock_kill(int pid, int sig)
{
	if (pid > 0) {
		assert(pid == allowed && sig == SIGTERM);
		return kill(pid, sig);
	}
	assert(as_init && pid == -1 && nsignals < 4);
	signals[nsignals++] = sig;
	return 0;
}
static int mock_socket(int domain, int type, int protocol)
{
	assert(domain == AF_UNIX && (type & SOCK_NONBLOCK) && !protocol);
	++logged;
	return -1;
}
static int mock_reboot(void)
{
	assert(as_init && nsignals == 2 && signals[0] == SIGTERM && signals[1] == SIGKILL);
	++nsignals;
	return -1;
}
#define getpid() (as_init ? 1 : 42)
#define kill mock_kill
#define socket mock_socket
#define sync() ((void)0)
#define sleep(n) ((void)(n))
#define syscall(n, ...) ((n) == SYS_reboot ? mock_reboot() : syscall(n, __VA_ARGS__))
#define main init_entry
#include "init.c"
#undef main
#undef getpid
#undef kill

static void fixture(const char *name, const char *data)
{
	assert(write_text(name, data) == 0);
}

static void trace(const char *expected)
{
	char buf[128] = {0};
	int fd = open("trace", O_RDONLY);
	assert(fd >= 0 && read(fd, buf, sizeof(buf)) == (ssize_t)strlen(expected));
	close(fd);
	assert(!strcmp(buf, expected));
}

static void check_board(const char *path, int panel)
{
	struct table t;
	assert(!load(&t, path));
	int serial = 0, lcd = 0, daemons = 0, drain = 0;
	for (unsigned i = 0; i < t.n; ++i) {
		const struct job *j = t.jobs + i;
		if (j->action == SHUTDOWN && !strcmp(j->command, "/etc/init.d/rcK")) ++drain;
		if (!supervised(j)) continue;
		if (!*j->tty) ++daemons;
		else if (!strcmp(j->tty, "/dev/ttyGS1") && j->action == ASKFIRST) ++serial;
		else if (!strcmp(j->tty, "/dev/tty1") && j->action == RESPAWN) ++lcd;
	}
	assert(serial == 1 && lcd == panel && daemons == 2 && drain == 1);
	assert(!strcmp(t.jobs[panel ? 2 : 0].command, "/etc/init.d/rcS"));
}

static void await_exit(struct table *t, int expected)
{
	const long long timeout[] = {2, 0};
	/* Synchronous waits can leave a stale SIGCHLD. */
	for (int n = 0; n < 3; ++n) {
		assert(wait_signal(EVENT(SIGCHLD), timeout) == SIGCHLD);
		if (reap(t)) { assert(expected); return; }
		if (!expected && waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD) return;
	}
	abort();
}

int main(int argc, char **argv, char **envp)
{
	if (argc == 3 && !strcmp(argv[1], "child")) {
		sigset_t mask;
		assert(getsid(0) == getpid() && !sigprocmask(SIG_SETMASK, NULL, &mask));
		assert(!sigismember(&mask, SIGCHLD) && !sigismember(&mask, SIGTERM));
		assert(!strcmp(getenv("HOME"), "/") && !strcmp(getenv("SHELL"), "/bin/sh"));
		if (!strcmp(argv[2], "hold")) { alarm(5); pause(); return 1; }
		int fd = open("trace", O_WRONLY|O_CREAT|O_APPEND, 0600);
		assert(fd >= 0 && !write_all(fd, argv[2]));
		close(fd);
		return 0;
	}
	assert(argc == 2 || argc == 3);
	check_board(argv[1], 0);
	if (argc == 3) check_board(argv[2], 1);
	assert(init_entry(1, argv, envp) == 1);
	assert(!set_mask(EVENTS));
	environment(envp);
	struct table t;
	fixture("tab", "::sysinit:/proc/self/exe child a\n"
		"::once:/proc/self/exe child d\n"
		"::sysinit:/proc/self/exe child b\n"
		"::wait:/proc/self/exe child c\n"
		"::ctrlaltdel:/proc/self/exe child e\n"
		"::respawn:/proc/self/exe child hold\n");
	assert(load(&t, "tab") == 0);
	run(&t, SYSINIT);
	run(&t, WAIT);
	run(&t, ONCE);
	await_exit(&t, 0);
	run(&t, CAD);
	trace("abcde");
	assert(!supervise(&t));
	allowed = t.jobs[5].pid;
	assert(allowed > 1 && !supervise(&t) && t.jobs[5].pid == allowed);
	fixture("new", "::respawn:/proc/self/exe child hold\n");
	assert(!reload(&t, "new") && t.n == 1 && t.jobs[0].pid == allowed);
	fixture("bad", "::respawn:relative\n");
	assert(reload(&t, "bad") && t.n == 1 && t.jobs[0].pid == allowed);
	fixture("bad", "::once:/ok\n::bogus:/proc/self/exe\n");
	assert(reload(&t, "bad") && t.n == 1 && t.jobs[0].pid == allowed);
	fixture("bad", "::once:/cmd 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16\n");
	assert(reload(&t, "bad") && t.n == 1 && t.jobs[0].pid == allowed);
	fixture("new", "::respawn:/proc/self/exe child f\n"
		"::shutdown:/proc/self/exe child g\n");
	assert(!reload(&t, "new"));
	await_exit(&t, 0);
	assert(!supervise(&t));
	await_exit(&t, 1);
	assert(!t.jobs[0].pid && !supervise(&t));
	await_exit(&t, 1);
	trace("abcdeff");
	assert(reboot_command(SIGTERM) == LINUX_REBOOT_CMD_RESTART);
	assert(reboot_command(SIGUSR2) == LINUX_REBOOT_CMD_POWER_OFF);
	assert(reboot_command(SIGUSR1) == LINUX_REBOOT_CMD_HALT);
	assert(reboot_command(SIGPWR) == LINUX_REBOOT_CMD_HALT);
	as_init = 1;
	finish(&t, SIGQUIT);
	assert(!nsignals);
	finish(&t, SIGTERM);
	assert(nsignals == 3 && logged == 9);
	trace("abcdeffg");
	return 0;
}
C
pkg=$linux/buildroot-external/package
"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Os -Wall -Wextra -Werror \
	-I"$pkg/bootsyncd/src" -I"$pkg/lab-services/src" test.c -o test
set -- "$linux/m3-lab/rootfs-overlay/etc/inittab"
panel=$linux/m3-lab/rootfs-overlay-tab5/etc/inittab
if [ -f "$panel" ]; then set -- "$@" "$panel"; fi
timeout 12 ./test "$@"
echo "PASS: init ordering, reload, child reaping, shutdown and signal mapping"
