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
#include <sys/stat.h>
#include <stdio.h>
#include "watch-io.h"

static int foreign;
static int mock_fstat(int fd, struct stat *st)
{
	int rc = fstat(fd, st);
	if (!rc) st->st_uid = foreign;
	return rc;
}

/* Every execution is isolated even if the production path changes. */
static int mock_exec(const char *path, char *const args[], char *const envp[])
{
	assert(!strcmp(path, "/proc/self/exe") || !strcmp(path, "/usr/sbin/inetd"));
	return execve("/proc/self/exe", args, envp);
}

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
#define open(path, flags) open(!strcmp(path, "/run/.es-inetd-request") ? "request" : path, flags)
#define fstat mock_fstat
#define execve mock_exec
#define main init_entry
#include "init.c"
#undef main
#undef open
#undef fstat
#undef execve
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
		else if (!strcmp(j->tty, "/dev/tty1") && j->action == ASKFIRST) ++lcd;
	}
	assert(serial == 1 && lcd == panel && daemons == 2 && drain == 1);
	assert(t.nc == (unsigned)(serial + lcd));
	for (unsigned n = 0; n < t.nc; ++n) {
		assert(local_login(t.jobs + t.consoles[n].index));
		assert(t.consoles[n].fd == -1 && !t.consoles[n].retry);
	}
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

static void listener_ready(const char *expected)
{
	allowed = ssh.pid;
	assert(allowed > 1);
	for (int i = 0; i < 200 && access("config", F_OK); ++i) usleep(10000);
	char buf[64] = {0};
	int fd = open("config", O_RDONLY);
	assert(fd >= 0 && read(fd, buf, sizeof(buf)) == (ssize_t)strlen(expected));
	close(fd);
	assert(!strcmp(buf, expected) && !unlink("config"));
}

/* Exercise reload, duplicate starts, coalesced stop/start and both deadlines.
 * inetd is always the isolated argv-checking process, never a real listener. */
static void listener_test(void)
{
	struct table t;
	fixture("aux", "::respawn:/proc/self/exe child h\n");
	assert(!load(&t, "aux"));
	umask(077);
	fixture("request", "normal\nextra");
	refresh_ssh();
	assert(!ssh.wanted);
	fixture("request", "normal\n");
	assert(!chmod("request", 0644));
	refresh_ssh();
	assert(!ssh.wanted);
	assert(!chmod("request", 0600));
	foreign = 1;
	refresh_ssh();
	assert(!ssh.wanted);
	foreign = 0;
	assert(!rename("request", "other") && !symlink("other", "request"));
	refresh_ssh();
	assert(!ssh.wanted);
	assert(!unlink("request") && !mkfifo("request", 0600));
	refresh_ssh();
	assert(!ssh.wanted && !unlink("request") && !rename("other", "request"));

	refresh_ssh();
	assert(ssh.wanted == NORMAL);
	supervise_ssh();
	listener_ready("/etc/inetd.conf");
	const long long timeout[] = {1, 0};
	assert(!kill(getpid(), SIGHUP) && wait_signal(EVENT(SIGHUP), timeout) == SIGHUP);
	refresh_ssh();
	assert(!reload(&t, "aux"));
	supervise_ssh();
	assert(ssh.pid == allowed && !ssh.stopping);
	/* A crash schedules a two-second retry. A pending unrelated job
	 * still gets its earlier deadline. Repeated HUP cannot reset either. */
	uint64_t before = now_ms();
	assert(!kill(allowed, SIGTERM));
	await_exit(&t, 0);
	assert(!ssh.pid && ssh.retry);
	uint64_t due = ssh.retry;
	uint64_t start = now_ms();
	assert(due >= before + 2000 && due <= start + 2000);
	refresh_ssh();
	supervise_ssh();
	assert(!ssh.pid && ssh.retry == due);
	assert(wait_jobs(&t, start + 20, 0) < 0 && errno == EAGAIN);
	assert(!supervise(&t));
	await_exit(&t, 1);
	supervise_ssh();
	assert(!ssh.pid && ssh.retry == due);
	while (now_ms() < due) assert(wait_jobs(&t, 0, 0) < 0 && errno == EAGAIN);
	supervise_ssh();
	listener_ready("/etc/inetd.conf");
	assert(!ssh.retry);

	/* A new inode with the same mode is a new request. Don't start
	 * its listener until the previous child has actually been reaped. */
	fixture("fresh", "normal\n");
	assert(!rename("fresh", "request"));
	refresh_ssh();
	supervise_ssh();
	assert(ssh.stopping && ssh.pid == allowed);
	await_exit(&t, 0);
	assert(!ssh.pid && !ssh.retry && !ssh.stopping);
	supervise_ssh();
	listener_ready("/etc/inetd.conf");
	assert(!unlink("request"));
	refresh_ssh();
	await_exit(&t, 0);
	supervise_ssh();
	assert(!ssh.wanted && !ssh.pid && !ssh.retry);
	fixture("request", "keys\n");
	refresh_ssh();
	assert(ssh.wanted == KEYS);
	supervise_ssh();
	listener_ready("/run/inetd.conf");
	/* A stop during a second crash backoff cancels the retry. */
	assert(!kill(allowed, SIGTERM));
	await_exit(&t, 0);
	assert(ssh.retry && !unlink("request"));
	refresh_ssh();
	assert(!ssh.retry && !ssh.wanted);
	fixture("request", "keys\n");
	refresh_ssh();
	supervise_ssh();
	listener_ready("/run/inetd.conf");
}

int main(int argc, char **argv, char **envp)
{
	if (!strcmp(argv[0], "/usr/sbin/inetd")) {
		assert(argc == 5 && !strcmp(argv[1], "-f") && !strcmp(argv[2], "-R"));
		assert(!strcmp(argv[3], "10"));
		fixture("config.tmp", argv[4]);
		assert(!rename("config.tmp", "config"));
		alarm(5);
		pause();
		return 1;
	}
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
	assert(logged == 8);
	listener_test();
	int before = logged;
	as_init = 1;
	finish(&t, SIGQUIT);
	assert(!nsignals);
	finish(&t, SIGTERM);
	assert(nsignals == 3 && logged == before + 1 && ssh.stopping && !ssh.wanted);
	await_exit(&t, 0);
	assert(!ssh.pid && !ssh.retry);
	trace("abcdeffhg");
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
echo "PASS: init ordering, reload, independent SSH backoff, child reaping and shutdown"
