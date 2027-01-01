// SPDX-License-Identifier: GPL-2.0-only
/* Idle supervisor for NOMMU. Keep FAT, credential and flash operations in
 * the existing, synchronous shell worker. No shell or child on idle ticks. */
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "network.h"

#ifndef ROOT
#define ROOT ""
#endif
#define RUN ROOT "/run/"
#define IMAGE ROOT "/tmp/boot.img"
#define UDC ROOT "/sys/class/udc"
#define SEQ ROOT "/sys/module/usb_f_mass_storage/parameters/write_seq"
#define PENDING RUN ".bootsync-pending"
#define RESERVE RUN ".boot-reserve"
#define WORKER ROOT "/usr/sbin/bootsyncd"
#define NETWORK ROOT "/etc/init.d/S40network"

static volatile sig_atomic_t stopping;
static void stop(int sig) { (void)sig; stopping = 1; }
static int network_active;

/* Return the length (zero is a valid ejected LUN), or a negative error.
 * Never mistake a failed or truncated sysfs read for an ejection. */
static int line(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -errno;
	ssize_t n = read(fd, buf, size);
	close(fd);
	if (n < 0 || (size_t)n == size) return -1;
	if (n && buf[n-1] == '\n') --n;
	buf[n] = 0;
	return (int)n;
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
		execv(args[0], args);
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
		puts("[bootsync] could not launch network request");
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
		if (WIFSIGNALED(status))
			printf("[bootsync] S40network pid %ld killed by signal %d\n",
			       (long)pid, WTERMSIG(status));
		else if (WIFEXITED(status) && WEXITSTATUS(status))
			printf("[bootsync] S40network pid %ld exited with status %d\n",
			       (long)pid, WEXITSTATUS(status));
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

/* No glob(3) or fork. The shipped gadget has exactly one LUN. Reject
 * ambiguous or partially initialized configurations. */
static enum ownership ownership(void)
{
	static char file[512];
	char buf[256];
	if (!file[0]) {
		DIR *d = opendir(UDC);
		if (!d) return errno == ENOENT ? LOCAL : UNKNOWN;
		struct dirent *e;
		int count = 0;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.') continue;
			int n = snprintf(file, sizeof(file), UDC "/%s/device/udc/%s/gadget/lun0/file",
					 e->d_name, e->d_name);
			++count;
			if (n < 0 || (size_t)n >= sizeof(file)) count = 2;
		}
		closedir(d);
		if (count != 1) { file[0] = 0; return count ? UNKNOWN : LOCAL; }
	}
	int n = line(file, buf, sizeof(buf));
	if (n < 0) { file[0] = 0; return UNKNOWN; }
	if (!n) return EJECTED;
	return !strcmp(buf, IMAGE) ? HOST : UNKNOWN;
}

/* An optional counter is zero only if absent. Keep 32-bit rollover
 * independent of signed-long arithmetic. */
static int counter(const char *path, char *value)
{
	/* Check existence at open time. Read errors must not reset a counter. */
	int n = line(path, value, 21);
	if (n == -ENOENT) {
		strcpy(value, "0");
		return 0;
	}
	if (n <= 0 || value[strspn(value, "0123456789")]) return -1;
	return 0;
}

static int generation(char current[48])
{
	char seq[21], req[21];
	if (counter(SEQ, seq) || counter(RUN ".boot-request", req)) return -1;
	if ((seq[strlen(seq) - 1] - '0') & 1) return -1;
	snprintf(current, 48, "%s:%s", seq, req);
	return 0;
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
		printf("[bootsync] ownership=%s\n", names[state]);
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
		puts("[bootsync] NOT saved after retries; edit again or restart bootsyncd to retry");
		d->pending = 0;
	} else {
		d->pending = 1;
		d->delay = (1 << (d->attempts - 1)) - 1;
	}
	if (state == EJECTED && !d->pending) give_back(d);
}

int main(void)
{
	struct drive drive = {0};
	struct stat st;
	umask(077);
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGTERM, stop);
	signal(SIGINT, stop);
	if (line(RUN ".boot-done", drive.seen, sizeof(drive.seen)) <= 0)
		strcpy(drive.seen, "0:0");
	if (!stat(RUN ".bootsync-seen", &st)) drive.observed = st.st_mtime;
	drive.pending = !access(PENDING, F_OK) || !access(RUN ".boot-applying", F_OK);
	if (mark(RUN ".bootsync-ready")) return 1;
	puts(ownership() == LOCAL
	     ? "[bootsync] Daemon started; boot-edit changes are saved 3 s after they are written"
	     : "[bootsync] Daemon started; drive changes are saved 3 s after the host stops writing");
	unsigned log_ticks = 0;
	while (!stopping) {
		sleep(1);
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
