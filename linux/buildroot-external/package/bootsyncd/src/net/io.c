// SPDX-License-Identifier: GPL-2.0-only
/* Process, file and interface primitives shared by the network actions.
 * No shell expansion, no fork(), and no helper process per second of wait. */
#include "net.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <limits.h>
#include <net/if.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>

int read_line(const char *path, char *out, size_t cap)
{
	if (cap < 2) return -1;
	out[0] = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n;
	do n = read(fd, out, cap - 1); while (n < 0 && errno == EINTR);
	close(fd);
	if (n <= 0) return -1;
	out[n] = 0;
	size_t len = strcspn(out, "\r\n");
	if (len == cap - 1) { out[0] = 0; return -1; }
	out[len] = 0;
	return 0;
}

int read_int(const char *path)
{
	char s[40], *end;
	if (read_line(path, s, sizeof(s)) || s[0] < '0' || s[0] > '9') return 0;
	errno = 0;
	long n = strtol(s, &end, 10);
	return *end || errno || n > INT_MAX ? 0 : (int)n;
}

static int send_all(int fd, const char *s)
{
	size_t n = strlen(s);
	while (n) {
		ssize_t k = write(fd, s, n);
		if (k < 0 && errno == EINTR) continue;
		if (k <= 0) return -1;
		s += k;
		n -= k;
	}
	return 0;
}

/* Publish complete files only. In particular never expose a partial PSK
 * or a half-written request to another reader of /run. */
int put_file(const char *path, const char *data)
{
	char tmp[512];
	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid()) >= (int)sizeof(tmp))
		return -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0) return -1;
	int rc = send_all(fd, data);
	if (close(fd) || rc || rename(tmp, path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

int write_node(const char *file, const char *value)
{
	int fd = open(file, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) return -1;
	int rc = send_all(fd, value);
	return close(fd) ? -1 : rc;
}

void note(const char *fmt, ...)
{
	va_list args;
	char line[768];
	va_start(args, fmt);
	vsnprintf(line, sizeof(line)-1, fmt, args);
	va_end(args);
	strcat(line, "\n");
	int fd = open(ROOT "/dev/console", O_WRONLY | O_APPEND | O_NOCTTY | O_CLOEXEC);
	if (fd < 0 || send_all(fd, line)) send_all(STDOUT_FILENO, line);
	if (fd >= 0) close(fd);
}

void wait_seconds(unsigned int sec)
{
#ifdef NET_TEST
	(void)sec;
	if (access(RUN "test-tick", X_OK) == 0) {
		char delay[16];
		snprintf(delay, sizeof(delay), "%u", sec);
		CMD(RUN "test-tick", delay);
	}
#else
	struct timespec left = { .tv_sec = sec };
	while (nanosleep(&left, &left) < 0 && errno == EINTR) {}
#endif
}

static pid_t launch(const char *const *argv, int to, int from, int quiet)
{
	pid_t pid = vfork();
	if (pid == 0) {
		if (from >= 0) close(from);
		if (quiet) {
			int fd = open("/dev/null", O_RDWR);
			if (fd < 0 || dup2(fd, 0) < 0 || dup2(to < 0 ? fd : to, 1) < 0 ||
			    dup2(fd, 2) < 0) _exit(126);
			if (fd > 2) close(fd);
			if (to > 2) close(to);
		}
		execve(argv[0], (char *const *)argv, environ);
		_exit(127);
	}
	return pid;
}

static int reap(pid_t pid)
{
	int status;
	if (pid < 0) return -1;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR) return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

pid_t background(const char *const *args) { return launch(args, -1, -1, 1); }
int command_pass(const char *const *args) { return reap(launch(args, -1, -1, 0)); }

/* Keep draining the pipe even after the caller's buffer has filled. */
static int collect(const char *const *args, char *out, size_t cap,
		   void (*line)(const char *,void *), void *arg)
{
	int p[2], error = 0;
	if (out && cap) *out = 0;
	if (pipe(p)) return -1;
	pid_t pid = launch(args, p[1], p[0], 1);
	close(p[1]);
	char block[512], text[1024];
	size_t used = 0;
	while (pid >= 0) {
		ssize_t n = read(p[0], block, sizeof(block));
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) error = 1;
		if (n <= 0) break;
		for (ssize_t i = 0; i < n; ++i) {
			if (!line) {
				if (used + 1 < cap) out[used++] = block[i];
			} else if (block[i] == '\n') {
				text[used] = 0;
				line(text, arg);
				used = 0;
			} else if (used + 1 < sizeof(text)) text[used++] = block[i];
		}
	}
	close(p[0]);
	if (line && used) { text[used] = 0; line(text, arg); }
	if (out && cap) out[used] = 0;
	int rc = reap(pid);
	return error ? -1 : rc;
}

int command(const char *const *args, char *out, size_t cap)
{
	return out && cap ? collect(args, out, cap, NULL, NULL) : reap(background(args));
}

int stream_command(const char *const *args, void (*cb)(const char *, void *), void *arg)
{
	return collect(args, NULL, 0, cb, arg);
}

int process(const char *name, int sig)
{
	DIR *dir = opendir(ROOT "/proc");
	if (!dir) return sig ? -1 : 0;
	struct dirent *entry;
	int found = 0;
	while ((entry = readdir(dir))) {
		char *end, file[512], comm[64];
		long id = strtol(entry->d_name, &end, 10);
		if (*end || id <= 1 || id > INT_MAX || id == (long)getpid()) continue;
		snprintf(file, sizeof(file), ROOT "/proc/%ld/comm", id);
		if (read_line(file, comm, sizeof(comm)) || strcmp(comm, name)) continue;
		found = 1;
#ifndef NET_TEST
		if (sig) kill((pid_t)id, sig);
#else
		(void)sig;
#endif
	}
	closedir(dir);
	return found;
}

void clear_wpa(void)
{
	/* /var/run is a symlink to /run on the target. Only remove the
	 * wlan0 control socket and stale PID, never traverse a symlink. */
	unlink(RUN "wpa_supplicant/wlan0");
	rmdir(RUN "wpa_supplicant");
	unlink(RUN "wpa_supplicant.pid");
}

void set_host(const char *name)
{
	if (!*name) return;
#ifdef NET_TEST
	put_file(RUN "test-hostname", name);
#else
	sethostname(name, strlen(name));
#endif
}

#ifndef NET_TEST
static int address(int fd, struct ifreq *req, const char *ip, unsigned long op)
{
	struct sockaddr_in addr = { .sin_family = AF_INET };
	if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) return -1;
	memcpy(&req->ifr_addr, &addr, sizeof(addr));
	return ioctl(fd, op, req);
}
#endif

int set_iface(const char *name, const char *ip, const char *mask, int up)
{
#ifdef NET_TEST
	(void)name; (void)ip; (void)mask; (void)up;
	return 0;
#else
	if (strlen(name) >= IFNAMSIZ) return -1;
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) return -1;
	struct ifreq req = {0};
	strcpy(req.ifr_name, name);
	int rc = -1;
	if (ip && address(fd, &req, ip, SIOCSIFADDR)) goto out;
	if (mask && address(fd, &req, mask, SIOCSIFNETMASK)) goto out;
	if (ioctl(fd, SIOCGIFFLAGS, &req)) goto out;
	if (up) req.ifr_flags |= IFF_UP;
	else req.ifr_flags &= ~IFF_UP;
	rc = ioctl(fd, SIOCSIFFLAGS, &req);
out:
	close(fd);
	return rc;
#endif
}

int has_ip(void)
{
#ifdef NET_TEST
	return !access(RUN "test-ip", F_OK);
#else
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) return 0;
	struct ifreq req = { .ifr_name = "wlan0" };
	int ok = !ioctl(fd, SIOCGIFADDR, &req);
	close(fd);
	struct sockaddr_in addr;
	memcpy(&addr, &req.ifr_addr, sizeof(addr));
	return ok && addr.sin_addr.s_addr != INADDR_ANY;
#endif
}

int wlan_present(void)
{
	if (!access(ROOT "/sys/class/net", F_OK)) return !access(WLAN "ifindex", F_OK);
#ifdef NET_TEST
	return !access(RUN "test-ifindex", F_OK);
#else
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) return 0;
	struct ifreq req = { .ifr_name = "wlan0" };
	int ok = !ioctl(fd, SIOCGIFINDEX, &req);
	close(fd);
	return ok;
#endif
}
