// SPDX-License-Identifier: GPL-2.0-only
/* The apply lock survives exec into the small C6 wait worker. A writer
 * publishes one immutable request, then tries to become the drainer. */
#include "wifi.h"
#include <dirent.h>
#include <limits.h>
#include <sys/prctl.h>

#define GUARD LOCK ".guard"
#define PREFIX ".netapply.pending.req."
#define BATCH 16
#define KEY_BYTES 2048

int net_owns(void)
{
	return read_int(LOCK "/pid") == getpid();
}

int net_unlock(void)
{
	if (!net_owns()) return 1;
	return unlink(LOCK "/pid") || rmdir(LOCK);
}

int net_acquire(void)
{
	/* Never steal the short guard. A stale network lock is recoverable
	 * only after testing its owner inside this critical section. */
	for (int attempt = 0; mkdir(GUARD, 0700); ++attempt) {
		if (errno != EEXIST || attempt >= 19) return 1;
		usleep(1000);
	}
	int rc = 1;
	if (!reserved()) {
		int pid = read_int(LOCK "/pid");
		if (pid > 0 && kill(pid, 0) && errno == ESRCH) {
			unlink(LOCK "/pid");
			rmdir(LOCK);
		}
		if (!mkdir(LOCK, 0700)) {
			char s[32];
			snprintf(s, sizeof(s), "%ld\n", (long)getpid());
			if (!put_file(LOCK "/pid", s)) rc = 0;
			else rmdir(LOCK);
		}
	}
	rmdir(GUARD);
	return rc;
}

static void request_path(char *path, size_t cap, int seq)
{
	snprintf(path, cap, RUN PREFIX "%ld.%d", (long)getpid(), seq);
}

static int publish(int count, char **keys)
{
	char buf[KEY_BYTES], path[384];
	size_t used = 0;
	for (int i = 0; i < count; i++) {
		size_t len = strlen(keys[i]);
		if (len + used + 2 > sizeof(buf) || strpbrk(keys[i], "\r\n")) return 1;
		memcpy(buf + used, keys[i], len);
		used += len;
		buf[used++] = i + 1 == count ? '\n' : ' ';
	}
	buf[used] = 0;
	for (int seq = 0; seq < 1000; ++seq) {
		request_path(path, sizeof(path), seq);
		if (access(path, F_OK) && errno == ENOENT) return put_file(path, buf);
	}
	return 1;
}

/* Only complete requests enter the snapshot. Temporary files have an
 * extra .tmp suffix. Keep the snapshot small even under repeated saves. */
struct batch {
	char names[BATCH][64];
	int n;
	char keys[KEY_BYTES+1];
};

static int snapshot(struct batch *b)
{
	DIR *dir = opendir(RUN);
	if (!dir) return -1;
	b->n = 0;
	b->keys[0] = 0;
	size_t used = 0;
	int rc = 0;
	while (b->n < BATCH) {
		errno = 0;
		struct dirent *de = readdir(dir);
		if (!de) { if (errno) rc = -1; break; }
		const char *name = de->d_name;
		if (strcmp(name, ".netapply.pending")) {
			if (strncmp(name, PREFIX, sizeof(PREFIX)-1)) continue;
			const char *p = name + sizeof(PREFIX)-1;
			if (!*p || p[strspn(p, "0123456789.")]) continue;
		}
		if (strlen(name) >= sizeof(b->names[0])) continue;
		char path[384];
		snprintf(path, sizeof(path), RUN "%s", name);
		struct stat st;
		if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) continue;
		if ((size_t)st.st_size >= sizeof(b->keys) - used) {
			if (!b->n) rc = -1;
			break;
		}
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) { rc = -1; break; }
		ssize_t n = read(fd, b->keys + used, (size_t)st.st_size);
		close(fd);
		if (n != st.st_size) { rc = -1; break; }
		used += n;
		if (b->keys[used-1] != '\n' && used + 1 < sizeof(b->keys)) b->keys[used++] = ' ';
		b->keys[used] = 0;
		strcpy(b->names[b->n++], name);
	}
	closedir(dir);
	return rc ? rc : b->n;
}

static int complete(void)
{
	int old = read_int(DONE);
	char next[32];
	snprintf(next, sizeof(next), "%d\n", old == INT_MAX ? 1 : old+1);
	return put_file(DONE, next);
}

/* When starting or stopping there is no counter to advance unless a
 * writer queued work while that operation held the lock. */
static int drain(void)
{
	struct batch b;
	for (unsigned int pass = 0; pass < 64; ++pass) {
		int n = snapshot(&b);
		if (n < 0 || !net_owns() || reserved()) goto fail;
		if (n > 0) {
			char own[384], path[384];
			request_path(own, sizeof(own), 0);
			snprintf(path, sizeof(path), RUN "%s", b.names[0]);
			int single = n == 1 && !strcmp(own, path) && !strcmp(b.keys, "c6link\n");
			if (dispatch(b.keys, single) || !net_owns()) goto fail;
			for (int i = 0; i < n; i++) {
				snprintf(path, sizeof(path), RUN "%s", b.names[i]);
				if (unlink(path)) goto fail;
			}
			continue;
		}
		/* Advance the generation under the lock. No successor can
		 * read and overwrite an earlier value between read and rename. */
		if (complete()) goto fail;
		if (net_unlock()) return 1;
		/* A writer between snapshot and unlock either acquired the
		 * lock itself or left a complete request for us. */
		n = snapshot(&b);
		if (n < 0) return 1;
		if (!n) return 0;
		if (net_acquire()) return 0;
	}
fail:
	note("M3-lab: network apply failed while draining queued settings");
	net_unlock();
	return 1;
}

static int finish(const char *result)
{
	char own[384], key[32];
	request_path(own, sizeof(own), 0);
	if (!net_owns() || read_line(own, key, sizeof(key)) || strcmp(key, "c6link")) return 1;
	if (!strcmp(result, "failed"))
		note("M3-lab: C6 re-init failed; the link watch asks again later");
	else if (!strcmp(result, "rebound") || !strcmp(result, "spontaneous")) {
		if (*result == 's') report_reset();
		if (reload_network()) { net_unlock(); return 1; }
	} else return 1;
	if (!net_owns() || unlink(own)) { net_unlock(); return 1; }
	return drain();
}

static int apply(int count, char **keys)
{
	if (!count) return 0;
	if (publish(count, keys)) {
		note("M3-lab: cannot queue network settings");
		return 1;
	}
	if (net_acquire()) {
		wait_seconds(1);
		if (net_acquire()) {
			if (!access(GUARD, F_OK) && access(LOCK, F_OK)) {
				note("M3-lab: abandoned network guard; reboot to clear it");
				return 1;
			}
			return 0;
		}
	}
	return drain();
}

static int release_after(int rc)
{
	struct batch b;
	int pending = rc ? 0 : snapshot(&b);
	if (pending > 0) return drain();
	int error = net_unlock();
	if (rc) return rc;
	if (error || pending < 0) return 1;
	pending = snapshot(&b);
	if (pending > 0 && !net_acquire()) return drain();
	return pending < 0;
}

int main(int argc, char **argv)
{
#ifndef NET_TEST
	/* Same inherited system-work mark as run-system, without a second exec. */
	(void)prctl(0x45535459, 1L, 0L, 0L, 0L);
#endif
	const char *op = argc < 2 ? "start" : argv[1];
	if (reserved()) {
		note("C6 recovery: SDIO reserved until P4 reboot; do not reset during OTA");
		return 1;
	}
#ifdef TAB5
	if (!strcmp(op, "--ntp-sync") && argc == 3) return wifi_ntp_sync(argv[2]);
	if (!strcmp(op, "c6-stock-check") || !strcmp(op, "c6-stock-restore"))
		return argc == 3 ? stock_recovery(op, argv[2]) : 64;
#endif
	if (!strcmp(op, "--c6-finish") && argc == 3) return finish(argv[2]);
	if (!strcmp(op, "apply")) return apply(argc-2, argv+2);
	if (!strcmp(op, "restart") || !strcmp(op, "reload"))
		return apply(1, (char *[]){"full"});
	if (strcmp(op, "start") && strcmp(op, "stop")) {
		fprintf(stderr, "Usage: %s {start|stop|restart|reload|apply KEY...}\n", argv[0]);
		return 1;
	}
	if (net_acquire()) { note("network busy"); return 1; }
	int rc = 0;
	if (!strcmp(op, "start")) {
		set_iface("lo", "127.0.0.1", "255.0.0.0", 1);
		rc = start_network();
	} else {
		stop_network();
		wifi_status("STOPPED","none","none","none","none","none");
	}
	return release_after(rc);
}
