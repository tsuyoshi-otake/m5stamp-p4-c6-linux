// SPDX-License-Identifier: GPL-2.0-only
/* One supervisor per daemon. On NOMMU every process owns a copy of all
 * linked code and data. Use only Linux calls on the board, even for -p. */
#include "respawn-linux.h"

#define STOP_SIGNALS (BIT(SIGTERM) | BIT(SIGINT) | BIT(SIGHUP))
#define EVENTS (STOP_SIGNALS | BIT(SIGCHLD))

struct command {
	char **args;
	char **env;
	mask_t saved_mask;
};

static void write_all(int fd, const char *s, unsigned len)
{
	while (len) {
		int n = call(write, fd, s, len);
		if (n == -EINTR)
			continue;
		if (n <= 0)
			break;
		len -= n;
		s += n;
	}
}

static void write_pid(const char *file, unsigned pid)
{
	char buf[11];
	char *end = buf + sizeof(buf), *s = end;
	int fd = call(openat, AT_FDCWD, file, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd < 0)
		return;
	*--s = '\n';
	do {
		*--s = '0' + pid % 10;
		pid /= 10;
	} while (pid);
	write_all(fd, s, end - s);
	call(close, fd);
}

/* The child has no libc, signal handlers or heap. No parent stack frame
 * can be unwound here. exec failure must exit the child, never the parent. */
static _Noreturn void failed_exec(void)
{
	call(exit, 127);
	__builtin_unreachable();
}

static void try_exec(char *path, const struct command *cmd)
{
	char **args = cmd->args;
	if (call(execve, path, args, cmd->env) != -ENOEXEC)
		return;
	/* execvp's plain-text fallback. The program always follows at least
	 * argv[0]. Borrow that preceding slot so even a long argument list
	 * needs no second vector on the 16 KiB stack. The parent restores it. */
	args[-1] = (char *)"/bin/sh";
	args[0] = path;
	call(execve, args[-1], args - 1, cmd->env);
	failed_exec();
}

static const char *search_path(char **env)
{
	for (; *env; env++) {
		const char *p = *env;
		if (p[0] == 'P' && p[1] == 'A' && p[2] == 'T' &&
		    p[3] == 'H' && p[4] == '=')
			return p + 5;
	}
	return ":/bin:/usr/bin"; /* uClibc execvp default */
}

_Noreturn void child_exec(const struct command *cmd)
{
	char path[PATH_MAX];
	char *name = cmd->args[0];
	unsigned len = 0;
	if (call(rt_sigprocmask, SIG_SETMASK, &cmd->saved_mask, 0, sizeof(mask_t)) < 0)
		failed_exec();
	while (name[len]) {
		if (name[len] == '/') {
			try_exec(name, cmd);
			failed_exec();
		}
		len++;
	}
	const char *p = search_path(cmd->env);
	if (!*p || !len || len >= sizeof(path))
		failed_exec();
	for (;;) {
		unsigned n = 0;
		while (*p && *p != ':') {
			if (n < sizeof(path))
				path[n++] = *p;
			p++;
		}
		if (n && n < sizeof(path) && path[n-1] != '/')
			path[n++] = '/';
		if (n + len < sizeof(path)) {
			for (unsigned i = 0; i <= len; i++)
				path[n + i] = name[i];
			try_exec(path, cmd);
		}
		if (!*p)
			failed_exec();
		p++;
	}
}

#ifdef RESPAWN_RV32
extern int spawn(const struct command *cmd);
#else
static int spawn(const struct command *cmd)
{
	int pid = fork();
	if (pid == 0)
		child_exec(cmd);
	return pid;
}
#endif

/* Signals stay blocked through spawn, publication of the PID and reaping.
 * Wait synchronously so a stop cannot race a PID change or send two TERMs
 * during wpa_supplicant teardown. A SIGCHLD can also mean stop/continue. */
static int supervise(int pid)
{
	int stopping = 0;
	for (;;) {
		int sig = wait_signal(EVENTS, 0);
		if (sig != SIGCHLD) {
			stopping = sig < 0 ? -1 : 1;
			call(kill, pid, SIGTERM);
		}
		siginfo_t info;
		int rc;
		do {
			rc = call(waitid, P_PID, pid, &info,
			          stopping ? WEXITED : WEXITED | WNOHANG, 0);
		} while (rc == -EINTR);
		if (rc < 0)
			return -1;
		if (info.si_pid == pid)
			return stopping;
	}
}

static int seconds(const char *p, unsigned *out)
{
	unsigned n = 0;
	if (!*p)
		return -1;
	for (; *p; p++) {
		unsigned d = *p - '0';
		if (d > 9 || n > (~0U - d) / 10)
			return -1;
		n = n * 10 + d;
	}
	*out = n;
	return 0;
}

int main(int argc, char **argv, char **envp)
{
	const char *file = 0;
	unsigned delay = 2;
	int i = 1;
	while (i < argc && argv[i][0] == '-' && argv[i][1]) {
		char *opt = argv[i++] + 1;
		if (*opt == '-' && !opt[1])
			break;
		const char *value = opt[1] ? opt + 1 : argv[i++];
		if (!value)
			goto usage;
		if (*opt == 'p')
			file = value;
		else if (*opt != 'd' || seconds(value, &delay))
			goto usage;
	}
	if (i >= argc || !*argv[i])
		goto usage;

	struct command cmd = { .args = argv + i, .env = envp };
	mask_t mask = EVENTS;
	if (call(rt_sigprocmask, SIG_BLOCK, &mask, &cmd.saved_mask, sizeof(mask)) < 0 ||
	    reset_signal(SIGTERM) || reset_signal(SIGINT) ||
	    reset_signal(SIGHUP) || reset_signal(SIGCHLD))
		return 1;

	for (;;) {
		char *prev = argv[i-1], *prog = argv[i];
		int pid = spawn(&cmd);
		argv[i-1] = prev;
		argv[i] = prog;
		if (pid < 0) {
			static const char msg[] = "respawn: cannot start child\n";
			write_all(2, msg, sizeof(msg) - 1);
		} else {
			if (file)
				write_pid(file, pid);
			int stop = supervise(pid);
			if (file)
				call(unlinkat, AT_FDCWD, file, 0);
			if (stop)
				return stop < 0;
		}
		/* Exclude stale SIGCHLD events from the interruptible backoff. */
		const long long timeout[] = {delay, 0};
		int sig = wait_signal(STOP_SIGNALS, timeout);
		if (sig != -EAGAIN)
			return sig < 0;
	}
usage:
	{
		static const char msg[] = "usage: respawn [-d SECS] [-p PIDFILE] -- PROG [ARG...]\n";
		write_all(2, msg, sizeof(msg) - 1);
		return 2;
	}
}
