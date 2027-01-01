// SPDX-License-Identifier: GPL-2.0-only
/* Idle supervisor for NOMMU. Keep FAT, credential and flash operations in
 * the existing, synchronous shell worker. No shell or child on idle ticks. */
#include <sys/stat.h>
#include <sys/statfs.h>
#include <linux/magic.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <stddef.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "network.h"
#include "watch-io.h"

#ifndef ROOT
#define ROOT ""
#endif
#define RUN ROOT "/run/"
#define IMAGE ROOT "/tmp/boot.img"
#define UDC ROOT "/sys/class/udc"
#define DT ROOT "/sys/firmware/devicetree/base"
#define SEQ ROOT "/sys/module/usb_f_mass_storage/parameters/write_seq"
#define PENDING RUN ".bootsync-pending"
#define RESERVE RUN ".boot-reserve"
#define WORKER ROOT "/usr/sbin/bootsyncd"
#define NETWORK ROOT "/etc/init.d/S40network"

static volatile sig_atomic_t stopping;
static void stop(int sig) { (void)sig; stopping = 1; }
static int network_active;

#ifdef BOOTSYNC_RV32
/* Only single-threaded libc helpers are linked on the board. Use the
 * Linux RV32 kernel signal layout (no restorer, 64 signal bits). */
static char **boot_env;

static int install_stop(int sig)
{
	const struct {
		void (*handler)(int);
		unsigned long flags, mask[2];
	} act = {.handler = stop, .flags = SA_RESTART};
	return syscall(SYS_rt_sigaction, sig, &act, NULL, sizeof(act.mask));
}

static int wait_tick(void)
{
	const long long second[2] = {1, 0};
	return syscall(SYS_clock_nanosleep_time64, CLOCK_MONOTONIC, 0, second, NULL);
}
#else
#define boot_env environ
static int install_stop(int sig) { return signal(sig, stop) == SIG_ERR ? -1 : 0; }
static int wait_tick(void) { sleep(1); return 0; }
#endif

/* Return the length (zero is a valid ejected LUN), or a negative error.
 * Never mistake a failed or truncated sysfs read for an ejection. */
static int read_attr(const char *path, char *buf, size_t size, int *cached)
{
	/* The sysfs paths are deep on the Stamp. Reuse only descriptors,
	 * never values. Drop an empty or failing attribute immediately.
	 * Files in /run can be replaced by rename and must be reopened. */
	int fd = cached ? *cached : -1;
	if (fd < 0) {
		fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) return -errno;
		struct statfs fs;
		if (cached && !fstatfs(fd, &fs) && fs.f_type == SYSFS_MAGIC)
			*cached = fd;
	}
	ssize_t n = cached && *cached >= 0 ? pread(fd, buf, size, 0) : read(fd, buf, size);
	if (n > 0 && (size_t)n < size && buf[n - 1] == '\n') --n;
	if (!cached || *cached < 0 || n <= 0 || (size_t)n == size) {
		close(fd);
		if (cached) *cached = -1;
	}
	if (n < 0 || (size_t)n == size) return -1;
	buf[n] = 0;
	return (int)n;
}

static int line(const char *path, char *buf, size_t size)
{
	return read_attr(path, buf, size, NULL);
}

static int mark(const char *path)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) return -1;
	return close(fd);
}

static int launch(char *const args[], int async)
{
	/* Only async-signal-safe calls between vfork and exec. Open /dev/null
	 * in the parent and keep all descriptor changes in the child. */
	int fd = async ? open("/dev/null", O_RDWR) : -1;
	if (async && fd < 0) return -1;
	pid_t pid = vfork();
	if (!pid) {
		if (fd >= 0) {
			dup2(fd, 0); dup2(fd, 1); dup2(fd, 2);
			if (fd > 2) close(fd);
		}
		execve(args[0], args, boot_env);
		_exit(127);
	}
	if (fd >= 0) close(fd);
	if (pid < 0) return -1;
	if (async) {
		network_active = 1;
		return 0;
	}
	int status;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR) return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int network_request(const char *verb, const char *args)
{
	char words[512], *argv[48] = {NETWORK, (char *)verb};
	size_t count = 2;
	if (!args) args = "";
	if (strlen(args) >= sizeof(words)) return -1;
	strcpy(words, args);
	char *next = words, *w;
	while ((w = strsep(&next, " \t")) != NULL) {
		if (!*w) continue;
		if (count + 1 >= sizeof(argv) / sizeof(argv[0])) return -1;
		argv[count++] = w;
	}
	/* S40network writes files intended to be readable by users. */
	mode_t mask = umask(022);
	int rc = launch(argv, 1);
	umask(mask);
	if (rc < 0)
		watch_log("could not launch network request");
	return rc;
}

/* Only S40network runs asynchronously. Save workers are waited for by
 * launch() before control returns to the main loop. */
static void reap_network(void)
{
	int status;
	pid_t pid;
	if (!network_active) return;
	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		char msg[96];
		if (!WIFSIGNALED(status) && (!WIFEXITED(status) || !WEXITSTATUS(status)))
			continue;
		format_text(msg, sizeof(msg), "S40network pid %ld %s %d", (long)pid,
			    WIFSIGNALED(status) ? "killed by signal" : "exited with status",
			    WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
		watch_log(msg);
	}
	/* Zero means at least one worker is still running. Retry on EINTR. */
	if (pid < 0 && errno == ECHILD) network_active = 0;
}

static int worker(const char *action, const char *mode, const char *generation)
{
	char *args[] = {"/bin/sh", WORKER, (char *)action, (char *)mode,
			(char *)generation, NULL};
	return launch(args, 0);
}

enum ownership { UNKNOWN, LOCAL, HOST, EJECTED };

/* Scan a single controller without allocating a DIR stream. Count all
 * entries, including those in a later batch. Return 1 for one controller,
 * 0 for none and -1 for a partial or ambiguous scan. */
static int find_lun(char *file, size_t size)
{
	struct entry {
		unsigned long long ino;
		long long off;
		unsigned short len;
		unsigned char type;
		char name[];
	};
	_Alignas(struct entry) char buf[512];
	int fd = open(UDC, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) return errno == ENOENT ? 0 : -1;
	int result = -1;
	int found = 0;
	for (;;) {
		long n = syscall(SYS_getdents64, fd, buf, sizeof(buf));
		if (n < 0) break;
		if (!n) {
			result = found;
			break;
		}
		for (long pos = 0; pos < n;) {
			struct entry *e = (struct entry *)(buf + pos);
			size_t head = offsetof(struct entry, name);
			if ((size_t)(n - pos) <= head || e->len <= head ||
			    e->len > n - pos || e->len % _Alignof(struct entry) ||
			    !memchr(e->name, 0, e->len - head)) goto out;
			pos += e->len;
			if (e->name[0] == '.') continue;
			if (found) goto out;
			int len = format_text(file, size, UDC "/%s/device/udc/%s/gadget/lun0/file",
					      e->name, e->name);
			if (len < 0 || (size_t)len >= size) goto out;
			found = 1;
		}
	}
out:
	close(fd);
	if (result != 1) file[0] = 0;
	return result;
}

/* An empty directory alone may just mean late gadget initialization.
 * Only the fixed Tab5 topology lets us skip future controller scans. */
static int dt_is(const char *path, const char *value)
{
	char text[32];
	return line(path, text, sizeof(text)) == (int)strlen(value) + 1 &&
	       !strcmp(text, value);
}

static enum ownership ownership(void)
{
	static int lun_fd = -1;
	static int local_only, checked;
	static char file[512];
	if (local_only) return LOCAL;
	char buf[256];
	if (!file[0]) {
		int found = find_lun(file, sizeof(file));
		if (found < 0) return UNKNOWN;
		if (!found && !checked) {
			checked = 1;
			local_only = dt_is(DT "/model", "M5Stack Tab5") &&
				dt_is(DT "/soc/usb@50040000/status", "disabled") &&
				dt_is(DT "/soc/usb@50000000/dr_mode", "host");
		}
		if (!found) return LOCAL;
	}
	int n = read_attr(file, buf, sizeof(buf), &lun_fd);
	if (n < 0) { file[0] = 0; return UNKNOWN; }
	if (!n) return EJECTED;
	return !strcmp(buf, IMAGE) ? HOST : UNKNOWN;
}

/* An optional counter is zero only if absent. Keep 32-bit rollover
 * independent of signed-long arithmetic. */
static int counter(const char *path, char *value, int *cached)
{
	/* Check existence at open time. Read errors must not reset a counter. */
	int n = read_attr(path, value, 21, cached);
	if (n == -ENOENT) {
		strcpy(value, "0");
		return 0;
	}
	if (n <= 0 || strspn(value, "0123456789") != (size_t)n) return -1;
	return 0;
}

static int generation(char current[48])
{
	static int seq_fd = -1;
	if (counter(SEQ, current, &seq_fd)) return -1;
	size_t len = strlen(current);
	if ((current[len - 1] - '0') & 1) return -1;
	current[len] = ':';
	return counter(RUN ".boot-request", current + len + 1, NULL);
}

struct drive {
	char seen[48];
	time_t observed;
	int pending, quiet, attempts, delay, reattach, success;
	enum ownership last;
};

static void give_back(struct drive *d)
{
	int rc = worker("--return", d->success ? "1" : "0", "");
	d->reattach = rc ? 4 : 0;
}

static int editor_ready(void)
{
	char text[32], *end;
	if (access(RESERVE "/ready", F_OK)) return 0;
	if (line(RESERVE "/pid", text, sizeof(text)) <= 0) return 1;
	long pid = strtol(text, &end, 10);
	if (*end || pid <= 0 || pid > 2147483647L) return 1;
	return !kill((pid_t)pid, 0) || errno != ESRCH;
}

static void drive_tick(struct drive *d)
{
	enum ownership state = ownership();
	if (state != d->last) {
		static const char *const names[] = {"error", "no-drive", "host-owned", "device-owned"};
		char msg[48];
		format_text(msg, sizeof(msg), "ownership=%s", names[state]);
		watch_log(msg);
		d->last = state;
	}
	if (state == UNKNOWN) { d->quiet = 0; return; }
	if (state == EJECTED) {
		if (editor_ready()) return;
		if (d->reattach > 0) {
			if (!--d->reattach) give_back(d);
			return;
		}
	} else d->reattach = 0;

	struct stat st;
	char current[48];
	if (generation(current) || stat(IMAGE, &st)) {
		if (!d->pending) mark(PENDING);
		d->pending = 1;
		d->quiet = 0;
		return;
	}
	if (strcmp(d->seen, current) || st.st_mtime > d->observed) {
		if (mark(PENDING)) return;
		strcpy(d->seen, current);
		d->observed = st.st_mtime;
		d->pending = 1;
		d->quiet = d->delay = d->attempts = 0;
		if (state != EJECTED) return;
	}
	if (d->attempts > 3) {
		if (state == EJECTED && !access(RESERVE, F_OK)) {
			if (access(RESERVE "/error", F_OK)) mark(RESERVE "/error");
		}
		return;
	}
	if (state != EJECTED && (!d->pending || ++d->quiet < 3)) return;
	if (d->delay > 0) { --d->delay; return; }
	/* Mark before launching the worker, even on an immediate eject.
	 * The worker rechecks the expected generation before and after copy. */
	if (mark(PENDING)) return;
	d->success = !worker("--save", state == EJECTED ? "eject" : "settle", current);
	if (d->success) {
		d->pending = d->attempts = 0;
		unlink(PENDING);
	} else if (++d->attempts > 3) {
		watch_log("NOT saved after retries; edit again or restart bootsyncd to retry");
		d->pending = 0;
	} else {
		d->pending = 1;
		d->delay = (1 << (d->attempts - 1)) - 1;
	}
	if (state == EJECTED && !d->pending) give_back(d);
}

int main(int argc, char **argv, char **envp)
{
	(void)argc;
	(void)argv;
#ifdef BOOTSYNC_RV32
	boot_env = envp;
#else
	(void)envp;
#endif
	struct drive drive = {0};
	struct stat st;
	umask(077);
	if (install_stop(SIGTERM) || install_stop(SIGINT)) return 1;
	if (line(RUN ".boot-done", drive.seen, sizeof(drive.seen)) <= 0)
		strcpy(drive.seen, "0:0");
	if (!stat(RUN ".bootsync-seen", &st)) drive.observed = st.st_mtime;
	drive.pending = !access(PENDING, F_OK) || !access(RUN ".boot-applying", F_OK);
	if (mark(RUN ".bootsync-ready")) return 1;
	watch_log(ownership() == LOCAL
	          ? "Daemon started; boot-edit changes are saved 3 s after they are written"
	          : "Daemon started; drive changes are saved 3 s after the host stops writing");
	unsigned log_ticks = 0;
	while (!stopping) {
		if (wait_tick() < 0 && errno != EINTR) return 1;
		if (stopping) break;
		reap_network();
		network_tick();
		if (++log_ticks == 30) {
			log_ticks = 0;
			if (!stat(RUN "autorun.log", &st) && st.st_size > 65536)
				worker("--trim", "", "");
		}
		drive_tick(&drive);
	}
	return 0;
}
