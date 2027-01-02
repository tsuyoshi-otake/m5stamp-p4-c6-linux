// SPDX-License-Identifier: GPL-2.0-only
#include "os.h"

int signals(int ignore)
{
	const int list[] = {SIGINT, SIGQUIT, SIGPIPE};
	struct sigaction sa = { .sa_handler = ignore ? SIG_IGN : SIG_DFL };
	for (unsigned i = 0; i < sizeof(list)/sizeof(list[0]); i++) {
#ifdef M5_RV32
		if (raw_call(__NR_rt_sigaction, list[i], &sa, 0, 8)) return -1;
#else
		if (sigaction(list[i], &sa, NULL)) return -1;
#endif
	}
	return 0;
}

static void release(int fd)
{
	if (fd > 2) close(fd);
}

int redirect(const struct command *c, int *in, int *out)
{
	if (c->in) {
		release(*in);
		*in = open(c->in, O_RDONLY | O_CLOEXEC, 0);
		if (*in < 0) return -1;
	}
	if (c->out) {
		release(*out);
		int flags = O_WRONLY | O_CLOEXEC | O_CREAT | (c->append ? O_APPEND : O_TRUNC);
		*out = open(c->out, flags, 0666);
		if (*out < 0) return -1;
	}
	return 0;
}

struct request {
	char **args;
	const char *path;
	int in, out;
};

/* The RV32 parent is suspended here. Only touch local scratch space and
 * this child's descriptor table. All extra descriptors are close-on-exec. */
static int attempt(char *path, char **args)
{
	execve(path, args, environment);
	if (errno == ENOEXEC) {
		char *script[MAX_ARGS + 2] = {"/bin/sh", path};
		for (int i = 1; args[i]; ++i) script[i+1] = args[i];
		execve(script[0], script, environment);
		_exit(126);
	}
	return errno;
}

_Noreturn void child_exec(void *data)
{
	const struct request *r = data;
	if (signals(0) || (r->in && dup3(r->in, 0, 0) < 0) ||
	    (r->out != 1 && dup3(r->out, 1, 0) < 0)) _exit(126);
	char *name = r->args[0];
	int err = ENOENT;
	if (strchr(name, '/')) err = attempt(name, r->args);
	else if (*name) {
		const char *p = r->path;
		char path[2 * LINE_MAX_SH + 2];
		size_t len = strlen(name);
		for (;;) {
			const char *end = strchr(p, ':');
			size_t n = end ? (size_t)(end-p) : strlen(p);
			if (n + len + 2 <= sizeof(path)) {
				memcpy(path, p, n);
				if (n) path[n++] = '/';
				strcpy(path + n, name);
				int rc = attempt(path, r->args);
				if (rc != ENOENT && rc != ENOTDIR) {
					err = rc;
					if (rc != EACCES) break;
				}
			} else err = ENAMETOOLONG;
			if (!end) break;
			p = end + 1;
		}
	}
	emit(2, "m5sh: ");
	emit(2, name);
	int missing = err == ENOENT || err == ENOTDIR;
	emit(2, missing ? ": not found\n" : err == ENOMEM ? ": out of memory\n" : ": cannot execute\n");
	_exit(missing ? 127 : 126);
}

#ifndef M5_RV32
static int spawn(void *request)
{
	int pid = fork();
	if (!pid) child_exec(request);
	return pid;
}
#endif

int launch(struct pipeline *p)
{
	int pids[MAX_CMDS], n = 0, in = 0, status = 1;
	const char *path = sh_getenv("PATH");
	if (!path) path = "/bin:/usr/bin";
	for (int i = 0; i < p->n; ++i) {
		int fds[2] = {-1, 1};
		if (i+1 < p->n && pipe2(fds, O_CLOEXEC) < 0) {
			release(in);
			goto fail;
		}
		struct request r = {p->cmd[i].argv, path, in, fds[1]};
		int pid = -1;
		if (!redirect(&p->cmd[i], &r.in, &r.out)) pid = spawn(&r);
		release(r.in);
		release(r.out);
		if (pid < 0) {
			release(fds[0]);
			goto fail;
		}
		pids[n++] = pid;
		in = fds[0];
	}
	goto reap;
fail:
	emit(2, "m5sh: redirect or spawn failed\n");
	for (int i = 0; i < n; ++i) kill(pids[i], SIGKILL);
reap:
	for (int i = 0; i < n; ++i) {
		siginfo_t info;
		int rc;
		do rc = waitid(P_PID, pids[i], &info, WEXITED); while (rc < 0 && errno == EINTR);
		if (!rc && i == p->n - 1)
			status = info.si_code == CLD_EXITED ? info.si_status : 128 + info.si_status;
	}
	return status;
}
