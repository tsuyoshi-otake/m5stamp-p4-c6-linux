// SPDX-License-Identifier: GPL-2.0-only
/* One M3-lab IPv4 SSH listener. Keep S85ssh's two configurations and
 * BusyBox's nowait.N semantics, without a resident service database. */
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WRAPPER "/usr/sbin/run-system"
#ifdef INETD_TEST
#define LOCAL_IP INADDR_LOOPBACK
#define PROGRAM TEST_PROGRAM
#define SELF "/proc/self/exe"
#define MINUTE 2
#else
#define LOCAL_IP INADDR_ANY
#define PROGRAM WRAPPER
#define SELF "/usr/sbin/inetd"
#define MINUTE 60
#endif

/* Report errors with daemon.err priority without blocking the listener
 * on syslogd or loading libc's syslog and date formatting code. */
static void warn(const char *message)
{
#ifndef INETD_TEST
	const struct sockaddr_un log = { .sun_family = AF_UNIX, .sun_path = "/dev/log" };
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd >= 0) {
		ssize_t n = sendto(fd, message, strlen(message) - 1, MSG_NOSIGNAL,
				   (const struct sockaddr *)&log, sizeof(log));
		close(fd);
		if (n >= 0) return;
	}
#endif
	/* Last-resort diagnostic. A failed stderr cannot be logged again. */
	ssize_t written = write(2, message + 4, strlen(message + 4));
	(void)written;
}
#define WARN(msg) warn("<27>inetd: " msg "\n")

static volatile sig_atomic_t stopping, reload;

static void event(int sig)
{
	if (sig == SIGHUP) reload = 1;
	else if (sig != SIGCHLD) stopping = 1;
}

struct service {
	unsigned port, limit;
	/* run-system -u dropbear [-s] -i -g -r key NULL */
	char *arg[9];
	char data[2048];
};

static int number(const char *s)
{
	int n = 0;
	if (!s || !*s) return -1;
	for (; *s; ++s) {
		if (*s < '0' || *s > '9') return -1;
		n = n * 10 + *s - '0';
		if (n > 65535) return -1;
	}
	return n;
}

/* Fail closed on other services, duplicate rules and missing SSH options.
 * S85ssh inserts -s before -i for keys-only logins. Never lose -u or -g. */
static int parse(struct service *s, int limit)
{
	char *lines, *next;
	int found = 0;
	for (char *line = strtok_r(s->data, "\n", &lines); line;
	     line = strtok_r(NULL, "\n", &lines)) {
		char *p = strtok_r(line, " \t\r", &next);
		if (!p || *p == '#') continue;
		int port = number(p);
#ifdef INETD_TEST
		if (port < 1024) return -1;
#else
		if (port != 22) return -1;
#endif
		if (found++) return -1;
		s->port = port;
#define TOKEN() strtok_r(NULL, " \t\r", &next)
#define EXPECT(str) do { p = TOKEN(); if (!p || strcmp(p, str)) return -1; } while (0)
		EXPECT("stream");
		EXPECT("tcp");
		p = TOKEN();
		if (!p) return -1;
		if (!strncmp(p, "nowait.", 7)) limit = number(p + 7);
		else if (strcmp(p, "nowait")) return -1;
		if (limit < 0) return -1;
		s->limit = limit;
		EXPECT("root");
		EXPECT(WRAPPER);
		char **a = s->arg;
		EXPECT("run-system"); *a++ = p;
		EXPECT("-u"); *a++ = p;
		EXPECT("/usr/sbin/dropbear"); *a++ = p;
		p = TOKEN();
		if (p && !strcmp(p, "-s")) { *a++ = p; p = TOKEN(); }
		if (!p || strcmp(p, "-i")) return -1;
		*a++ = p;
		EXPECT("-g"); *a++ = p;
		EXPECT("-r"); *a++ = p;
		EXPECT("/run/dropbear_ed25519_host_key"); *a++ = p;
		*a = NULL;
		p = TOKEN();
		if (p && *p != '#') return -1;
#undef EXPECT
#undef TOKEN
	}
	return found ? 0 : -1;
}

static int load(struct service *s, const char *file, int limit)
{
	int fd = open(file, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t n = 0;
	while (n < sizeof(s->data)) {
		ssize_t k = read(fd, s->data + n, sizeof(s->data) - n);
		if (k < 0 && errno == EINTR) continue;
		if (!k) break;
		if (k < 0 || memchr(s->data + n, 0, k)) { close(fd); return -1; }
		n += k;
	}
	close(fd);
	if (n == sizeof(s->data)) return -1;
	s->data[n] = 0;
	return parse(s, limit);
}

static int listener(unsigned port)
{
	int yes = 1;
	struct sockaddr_in addr = {
		.sin_family = AF_INET, .sin_port = htons(port),
		.sin_addr.s_addr = htonl(LOCAL_IP)
	};
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) ||
	    bind(fd, (struct sockaddr *)&addr, sizeof(addr)) || listen(fd, 128)) {
		close(fd);
		return -1;
	}
	return fd;
}

static int launch(int fd, const char *path, char **args, char **env, sigset_t *mask)
{
	pid_t pid = vfork();
	if (!pid) {
		if (mask) {
			if (sigprocmask(SIG_SETMASK, mask, NULL)) _exit(126);
		} else if (setsid() < 0 || chdir("/")) _exit(126);
		for (int i = 0; i < 3; i++)
			if (dup2(fd, i) < 0) _exit(126);
		/* The accepted socket and listener are close-on-exec. */
		execve(path, args, env);
		_exit(127);
	}
	return pid < 0;
}

static long long seconds(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) _exit(1);
	return t.tv_sec;
}

static int serve(const char *file, int limit, char **env)
{
	struct service configs[2], *active = configs;
	sigset_t events, saved;
	struct sigaction action = { .sa_handler = event, .sa_flags = SA_NOCLDSTOP };
	const int signals[] = { SIGHUP, SIGTERM, SIGINT, SIGCHLD };
	sigemptyset(&events);
	sigemptyset(&action.sa_mask);
	for (unsigned i = 0; i < sizeof(signals)/sizeof(signals[0]); ++i)
		sigaddset(&events, signals[i]);
	if (sigprocmask(SIG_BLOCK, &events, &saved)) return 1;
	for (unsigned i = 0; i < sizeof(signals)/sizeof(signals[0]); ++i)
		if (sigaction(signals[i], &action, NULL)) return 1;

	if (load(active, file, limit)) { WARN("invalid SSH configuration"); return 1; }
	struct pollfd sock = { .fd = -1, .events = POLLIN };
	long long first = 0, retry = 0;
	unsigned count = 0;
	while (!stopping) {
		while (waitpid(-1, NULL, WNOHANG) > 0) {}
		if (reload) {
			reload = 0;
			struct service *spare = active == configs ? configs + 1 : configs;
			if (load(spare, file, limit) || spare->port != active->port)
				WARN("invalid reload, keeping SSH configuration");
			else active = spare;
		}
		struct timespec delay, *timeout = NULL;
		if (sock.fd < 0) {
			long long now = seconds();
			if (now >= retry && (sock.fd = listener(active->port)) < 0) {
				WARN("cannot bind SSH listener, retrying");
				retry = now + MINUTE;
			}
			if (sock.fd < 0) {
				delay.tv_sec = retry - now;
				delay.tv_nsec = 0;
				timeout = &delay;
			}
		}
		/* Atomically unblock events during the wait. No idle timer. */
		int rc = ppoll(&sock, 1, timeout, &saved);
		if (rc < 0 && errno != EINTR) return 1;
		if (rc <= 0 || stopping || reload) continue;
		int fd = accept4(sock.fd, NULL, NULL, SOCK_CLOEXEC);
		if (fd < 0) {
			if (errno == EAGAIN || errno == EINTR || errno == ECONNABORTED) continue;
			return 1;
		}
		if (active->limit) {
			if (++count == 1) first = seconds();
			else if (count >= active->limit) {
				long long now = seconds();
				count = 0;
				if (now - first <= MINUTE) {
					WARN("22/tcp: too many connections, pausing");
					close(fd);
					close(sock.fd);
					sock.fd = -1;
					retry = now + MINUTE;
					continue;
				}
			}
		}
		if (launch(fd, PROGRAM, active->arg, env, &saved))
			WARN("cannot start SSH handler");
		close(fd);
	}
	return 0;
}

int main(int argc, char **argv, char **env)
{
	const char *file = "/etc/inetd.conf";
	int foreground = 0, limit = 0, i = 1;
	for (; i < argc; ++i) {
		if (!strcmp(argv[i], "-f")) foreground = 1;
		else if (!strcmp(argv[i], "-R")) {
			if (++i >= argc || (limit = number(argv[i])) < 0) return 2;
		} else break;
	}
	if (i < argc) file = argv[i++];
	if (i != argc || *file == '-' || !*file) return 2;

	/* Ensure accepted fds are always above stderr. */
	int fd;
	do {
		fd = open("/dev/null", O_RDWR);
		if (fd < 0) return 1;
	} while (fd < 3);
	if (!foreground) {
		if (argc > 4 || *file != '/') return 2;
		char *args[6] = {argv[0], "-f"};
		for (i = 1; i < argc; ++i) args[i + 1] = argv[i];
		if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) return 1;
		return launch(fd, SELF, args, env, NULL);
	}
	close(fd);
	return serve(file, limit, env);
}
