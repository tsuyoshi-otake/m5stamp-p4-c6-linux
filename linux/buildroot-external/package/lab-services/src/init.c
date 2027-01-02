// SPDX-License-Identifier: GPL-2.0-only
/* PID 1 for the two M3-lab images. The inittab entries on these images
 * use absolute executables and space-separated arguments, no shell syntax.
 * Keep both the current and prospective tables within a 16 KiB stack. */
#include "watch-io.h"
#include <linux/reboot.h>
#include <signal.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>

enum action { SYSINIT, WAIT, ONCE, RESPAWN, ASKFIRST, RESTART, CAD, SHUTDOWN };
struct job {
	char tty[32], command[192];
	enum action action;
	pid_t pid;
};
enum { MAX_JOBS = 20, MAX_ARGS = 16 };
struct table { unsigned n; struct job jobs[MAX_JOBS]; };

/* Inittab is read only at boot and on SIGHUP. Reject a bad replacement
 * intact, before signalling any old workers. */
static int parse(struct job *j, char *line)
{
	static const char *const types[] = {
		"sysinit", "wait", "once", "respawn", "askfirst",
		"restart", "ctrlaltdel", "shutdown", NULL
	};
	char *levels = strchr(line, ':');
	if (!levels) return -1;
	*levels++ = 0;
	char *type = strchr(levels, ':');
	if (!type) return -1;
	char *command = strchr(++type, ':');
	if (!command) return -1;
	*command++ = 0;
	int i = 0;
	while (types[i] && strcmp(type, types[i])) ++i;
	if (!types[i]) return -1;
	if (!strncmp(line, "/dev/", 5)) line += 5;
	if (strchr(line, '/') || strlen(line) + 5 >= sizeof(j->tty)) return -1;
	j->tty[0] = 0;
	if (*line) format_text(j->tty, sizeof(j->tty), "/dev/%s", line);
	command += strspn(command, " \t");
	if ((*command == '-' ? command[1] : command[0]) != '/' || strlen(command) >= sizeof(j->command))
		return -1;
	unsigned n = 0;
	for (const char *p = command; *p; ) {
		if (++n > MAX_ARGS) return -1;
		p += strcspn(p, " \t");
		p += strspn(p, " \t");
	}
	strcpy(j->command, command);
	j->action = i;
	j->pid = 0;
	return 0;
}

static int load(struct table *t, const char *file)
{
	struct reader in;
	char buf[320];
	t->n = 0;
	if (reader_open(&in, file)) return -1;
	int bad = 0;
	for (;;) {
		errno = 0;
		if (!reader_line(buf, sizeof(buf), &in)) {
			bad = errno != 0;
			break;
		}
		if (strlen(buf) == sizeof(buf) - 1 && !strchr(buf, '\n')) {
			bad = 1;
			break;
		}
		buf[strcspn(buf, "\r\n")] = 0;
		char *s = buf + strspn(buf, " \t");
		if (!*s || *s == '#') continue;
		if (t->n == MAX_JOBS || parse(t->jobs + t->n, s)) {
			bad = 1;
			break;
		}
		++t->n;
	}
	reader_close(&in);
	return bad || !t->n ? -1 : 0;
}

static int supervised(const struct job *j)
{
	/* console-wait handles askfirst after exec, never block in vfork. */
	return j->action == RESPAWN || j->action == ASKFIRST;
}

static int reload(struct table *t, const char *file)
{
	struct table next;
	if (load(&next, file)) return -1;
	for (unsigned i = 0; i < t->n; ++i) {
		struct job *old = &t->jobs[i];
		if (old->pid <= 0) continue;
		unsigned k;
		for (k = 0; k < next.n; ++k) {
			struct job *j = &next.jobs[k];
			if (!j->pid && supervised(j) && !strcmp(old->tty, j->tty)
			    && !strcmp(old->command, j->command)) {
				j->pid = old->pid;
				break;
			}
		}
		if (k == next.n) kill(old->pid, SIGTERM);
	}
	t->n = next.n;
	memcpy(t->jobs, next.jobs, t->n * sizeof(struct job));
	return 0;
}

/* Log directly so PID 1 does not pull in syslog(3), stdio or time zones.
 * A missing or full log socket must not stall boot or recovery. */
static void log_start(const struct job *j, int pid)
{
	const struct sockaddr_un log = { .sun_family = AF_UNIX, .sun_path = "/dev/log" };
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return;
	char line[320];
	int n = format_text(line, sizeof(line), "<30>init: starting pid %d, tty '%s': '%s'",
			    pid, j->tty, j->command);
	if (n > 0 && n < (int)sizeof(line))
		sendto(fd, line, n, MSG_NOSIGNAL, (const struct sockaddr *)&log, sizeof(log));
	close(fd);
}

static void sane_terminal(void)
{
	struct termios term;
	if (ioctl(0, TCGETS, &term)) return;
	term.c_iflag = ICRNL | IXON | IXOFF;
	term.c_oflag = OPOST | ONLCR;
	term.c_lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK | ECHOCTL | ECHOKE | IEXTEN;
	term.c_cflag |= CREAD | CLOCAL | HUPCL;
	term.c_cc[VINTR] = 3;
	term.c_cc[VQUIT] = 28;
	term.c_cc[VERASE] = 127;
	term.c_cc[VKILL] = 21;
	term.c_cc[VEOF] = 4;
	term.c_cc[VSUSP] = 26;
	term.c_cc[VSTART] = 17;
	term.c_cc[VSTOP] = 19;
	ioctl(0, TCSETS, &term);
}

typedef unsigned long long mask_t;
#define EVENT(sig) (1ULL << ((sig) - 1))
#define EVENTS (EVENT(SIGCHLD) | EVENT(SIGHUP) | EVENT(SIGTERM) | EVENT(SIGUSR1) | \
		EVENT(SIGUSR2) | EVENT(SIGPWR) | EVENT(SIGINT) | EVENT(SIGQUIT) | \
		EVENT(SIGTSTP) | EVENT(SIGCONT))

/* Use Linux's eight-byte signal set, not libc's larger user-space type. */
static int set_mask(mask_t mask)
{
	return syscall(SYS_rt_sigprocmask, SIG_SETMASK, &mask, NULL, sizeof(mask));
}

static int wait_signal(mask_t mask, const long long *timeout)
{
#ifdef BOOTSYNC_RV32
	return syscall(SYS_rt_sigtimedwait_time64, &mask, NULL, timeout, sizeof(mask));
#else
	return syscall(SYS_rt_sigtimedwait, &mask, NULL, timeout, sizeof(mask));
#endif
}

static char *env[32];

static void environment(char **in)
{
	unsigned n = 0;
	env[n++] = "PATH=/sbin:/usr/sbin:/bin:/usr/bin";
	env[n++] = "SHELL=/bin/sh";
	env[n++] = "USER=root";
	env[n++] = "HOME=/";
	env[n++] = "TERM=linux";
	for (; *in && n + 1 < sizeof(env)/sizeof(env[0]); ++in) {
		if (!strncmp(*in, "TERM=", 5)) env[4] = *in;
		else if (strncmp(*in, "PATH=", 5) && strncmp(*in, "SHELL=", 6)
		         && strncmp(*in, "USER=", 5) && strncmp(*in, "HOME=", 5))
			env[n++] = *in;
	}
	env[n] = NULL;
}

static void execute(const struct job *j)
{
	char command[sizeof(j->command)], *args[MAX_ARGS + 1];
	strcpy(command, j->command);
	unsigned n = 0;
	char *p = command;
	while (*p) {
		args[n++] = p;
		p += strcspn(p, " \t");
		if (*p) *p++ = 0;
		p += strspn(p, " \t");
	}
	args[n] = NULL;
	if (*j->tty) {
		int fd = open(j->tty, O_RDWR | O_NOCTTY | O_NONBLOCK);
		if (fd < 0) return;
		if (fcntl(fd, F_SETFL, 0) < 0) return;
		for (int i = 0; i < 3; ++i)
			if (fd != i && dup2(fd, i) < 0) return;
		if (fd > 2) close(fd);
		if (*command == '-') ioctl(0, TIOCSCTTY, 0);
		sane_terminal();
	}
	execve(command + (*command == '-'), args, env);
}

static pid_t start(const struct job *j)
{
	pid_t pid = vfork();
	if (pid == 0) {
		/* Do not unwind a shared stack frame or edit the parent's table. */
		if (set_mask(0) == 0 && setsid() >= 0) execute(j);
		write_all(2, "init: cannot run ");
		write_all(2, j->command);
		write_all(2, "\n");
		_exit(127);
	}
	if (pid > 0) log_start(j, pid);
	else write_all(2, "init: cannot create child\n");
	return pid;
}

static void run(struct table *t, enum action type)
{
	for (unsigned i = 0; i < t->n; ++i) {
		const struct job *j = &t->jobs[i];
		if (j->action != type) continue;
		int pid = start(j);
		if (type != ONCE && pid > 0)
			while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
	}
}

/* The only dynamic job is the SSH listener. S85ssh publishes a private
 * file after preparing its key and configuration. No PID, command or
 * argument is ever read from that file. Keep this child out of inittab
 * replacement so reloading unrelated jobs cannot detach the listener. */
enum auth { OFF, NORMAL, KEYS };
static struct {
	pid_t pid;
	ino_t inode;
	enum auth wanted;
	int stopping;
	uint64_t retry;
} ssh;

static uint64_t now_ms(void)
{
#ifdef BOOTSYNC_RV32
	long long ts[2];
	if (syscall(SYS_clock_gettime64, CLOCK_MONOTONIC, ts)) _exit(1);
	return ts[0] * 1000ULL + (unsigned)ts[1] / 1000000U;
#else
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts)) _exit(1);
	return ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000;
#endif
}

static enum auth requested(ino_t *inode)
{
	struct stat st;
	char text[8];
	enum auth mode = OFF;
	int fd = open("/run/.es-inetd-request", O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) return OFF;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && !st.st_uid &&
	    (st.st_mode & 07777) == 0600 && st.st_nlink == 1) {
		ssize_t n = read(fd, text, sizeof(text));
		if (n == 7 && !memcmp(text, "normal\n", 7)) mode = NORMAL;
		if (n == 5 && !memcmp(text, "keys\n", 5)) mode = KEYS;
		if (mode) *inode = st.st_ino;
	}
	close(fd);
	return mode;
}

static void select_ssh(enum auth wanted, ino_t inode)
{
	if (wanted == ssh.wanted && inode == ssh.inode) return;
	/* A quick stop/start can coalesce into one SIGHUP. A replacement
	 * inode is a new request even when its auth mode is unchanged. */
	if (ssh.pid > 1 && !ssh.stopping) {
		ssh.stopping = 1;
		kill(ssh.pid, SIGTERM);
	}
	ssh.wanted = wanted;
	ssh.inode = inode;
	if (!wanted) ssh.retry = 0;
}

static void refresh_ssh(void)
{
	ino_t inode = 0;
	enum auth wanted = requested(&inode);
	select_ssh(wanted, inode);
}

static void supervise_ssh(void)
{
	if (!ssh.wanted || ssh.pid > 0) return;
	if (ssh.retry) {
		if (now_ms() < ssh.retry) return;
		/* A stop may have raced the retry timeout. */
		refresh_ssh();
		if (!ssh.wanted) return;
	}
	struct job j = {0};
	strcpy(j.command, ssh.wanted == KEYS ? "/usr/sbin/inetd -f -R 10 /run/inetd.conf"
					     : "/usr/sbin/inetd -f -R 10 /etc/inetd.conf");
	ssh.pid = start(&j);
	ssh.retry = ssh.pid > 0 ? 0 : now_ms() + 2000;
}

/* Sleep indefinitely when healthy. A failed listener must not delay
 * another job, nor can an unrelated SIGCHLD shorten either backoff. */
static int wait_jobs(uint64_t normal, int paused)
{
	if (paused || (!normal && !ssh.retry)) return wait_signal(EVENTS, NULL);
	uint64_t due = normal;
	if (!due || (ssh.retry && ssh.retry < due)) due = ssh.retry;
	uint64_t now = now_ms();
	unsigned left = due > now ? (unsigned)(due - now) : 0;
	const long long timeout[2] = {left / 1000, (left % 1000) * 1000000};
	return wait_signal(EVENTS, timeout);
}

static int reap(struct table *t)
{
	int retry = 0;
	for (;;) {
		pid_t pid = waitpid(-1, NULL, WNOHANG);
		if (pid < 0 && errno == EINTR) continue;
		if (pid <= 0) return retry;
		if (pid == ssh.pid) {
			ssh.pid = 0;
			if (!ssh.stopping && ssh.wanted) ssh.retry = now_ms() + 2000;
			ssh.stopping = 0;
			continue;
		}
		for (unsigned i = 0; i < t->n; ++i) {
			if (t->jobs[i].pid == pid) {
				t->jobs[i].pid = 0;
				retry = 1;
			}
		}
	}
}

static int supervise(struct table *t)
{
	int retry = 0;
	for (unsigned i = 0; i < t->n; ++i) {
		struct job *j = &t->jobs[i];
		if (supervised(j) && j->pid <= 0) {
			j->pid = start(j);
			if (j->pid <= 0) retry = 1;
		}
	}
	return retry;
}

static unsigned reboot_command(int sig)
{
	if (sig == SIGTERM) return LINUX_REBOOT_CMD_RESTART;
	if (sig == SIGUSR2) return LINUX_REBOOT_CMD_POWER_OFF;
	return LINUX_REBOOT_CMD_HALT;
}

static void reboot_kernel(unsigned cmd)
{
	syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, cmd, NULL);
}

static void delay_one_second(void)
{
#ifdef BOOTSYNC_RV32
	const long long delay[2] = {1, 0};
	syscall(SYS_clock_nanosleep_time64, CLOCK_MONOTONIC, 0, delay, NULL);
#else
	sleep(1);
#endif
}

static void finish(struct table *t, int sig)
{
	if (getpid() != 1) return;
	struct job *restart = NULL;
	if (sig == SIGQUIT) {
		for (unsigned i = 0; i < t->n; ++i)
			if (t->jobs[i].action == RESTART) { restart = &t->jobs[i]; break; }
		if (!restart) return;
	}
	/* Keep bootsyncd alive until rcK has drained a pending boot drive. */
	select_ssh(OFF, 0);
	run(t, SHUTDOWN);
	kill(-1, SIGTERM);
	sync();
	delay_one_second();
	kill(-1, SIGKILL);
	sync();
	if (restart) execute(restart);
	reboot_kernel(reboot_command(sig));
	write_all(2, "init: shutdown failed\n");
}

int main(int argc, char **argv, char **envp)
{
	if (getpid() != 1) {
		if (argc == 2 && !strcmp(argv[1], "-q")) return kill(1, SIGHUP) != 0;
		return 1;
	}
	while (set_mask(EVENTS)) delay_one_second();
	/* PID 1 can also be reached by exec from a console shell. Clear
	 * inherited ignores before any child unblocks these signals. */
	struct sigaction dfl = { .sa_handler = SIG_DFL };
	for (int sig = 1; sig <= 31; ++sig)
		if ((EVENTS & EVENT(sig)) || sig == SIGPIPE || sig == SIGTTOU || sig == SIGTTIN)
			syscall(SYS_rt_sigaction, sig, &dfl, NULL, sizeof(mask_t));
	environment(envp);
	reboot_kernel(LINUX_REBOOT_CMD_CAD_OFF);
	/* Best effort: inittab and every command use absolute paths, so
	 * even a failed directory change must not prevent PID 1 starting. */
	int cwd_result = chdir("/");
	(void)cwd_result;
	setsid();
	sane_terminal();
	struct table jobs;
	while (load(&jobs, "/etc/inittab")) {
		write_all(2, "init: cannot read /etc/inittab\n");
		delay_one_second();
	}
	run(&jobs, SYSINIT);
	run(&jobs, WAIT);
	run(&jobs, ONCE);
	/* No acknowledgement during rcS: it runs synchronously above. */
	refresh_ssh();
	uint64_t retry = 0;
	int paused = 0;
	for (;;) {
		if (reap(&jobs) && !retry) retry = now_ms() + 1000;
		if (!paused) {
			if (!retry || now_ms() >= retry)
				retry = supervise(&jobs) ? now_ms() + 1000 : 0;
			supervise_ssh();
		}
		int sig = wait_jobs(retry, paused);
		if (sig < 0) {
			if (errno != EAGAIN && errno != EINTR) delay_one_second();
		} else if (sig == SIGHUP) {
			refresh_ssh();
			if (reload(&jobs, "/etc/inittab")) write_all(2, "init: invalid reload\n");
		} else if (sig == SIGINT) run(&jobs, CAD);
		else if (sig == SIGTSTP) paused = 1;
		else if (sig == SIGCONT) paused = 0;
		else if (sig != SIGCHLD) finish(&jobs, sig);
	}
}
