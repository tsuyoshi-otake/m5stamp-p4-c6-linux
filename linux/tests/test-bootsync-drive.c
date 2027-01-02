// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the actual idle loop against an isolated drive and worker.
 * Step time explicitly so a stuck retry cannot make the test hang. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <sys/statfs.h>
#include <linux/magic.h>

/* Exercise the descriptor cache with ordinary files in a private tree. */
static int mock_sysfs;
static int test_statfs(int fd, struct statfs *fs)
{
	if (!mock_sysfs) return fstatfs(fd, fs);
	fs->f_type = SYSFS_MAGIC;
	return 0;
}
#define fstatfs test_statfs
#include <stdint.h>
static uint64_t now;
static uint64_t test_clock(void) { return now; }
#define drive_clock test_clock
#define ROOT "board"
#define main supervisor_main
#include "../buildroot-external/package/bootsyncd/src/bootsyncd.c"
#undef main
#undef fstatfs

uint64_t network_step(uint64_t ms, unsigned flags)
{
	(void)flags;
	return ms + 10000;
}

static void step(struct drive *d)
{
	now += 1000;
	drive_step(d, now, 0);
}

static void put(const char *p, const char *s)
{
	FILE *f = fopen(p, "w");
	assert(f && fputs(s, f) >= 0);
	assert(!fclose(f));
}

static int calls(void)
{
	FILE *f = fopen("calls", "r");
	int c, n = 0;
	if (!f) return 0;
	while ((c = getc(f)) != EOF)
		if (c == '\n') n++;
	fclose(f);
	return n;
}

static void ticks(struct drive *d, int count)
{
	while (count--) step(d);
}

static void check_sysfs(void)
{
	char text[8];
	int fd = -1;
	mock_sysfs = 1;
	put("attr", "host\n");
	assert(read_attr("attr", text, sizeof(text), &fd) == 4);
	assert(fd >= 0 && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
	int saved = fd;
	put("attr", "new\n");
	assert(read_attr("attr", text, sizeof(text), &fd) == 3);
	assert(fd == saved && !strcmp(text, "new"));
	put("attr", "\n");
	assert(!read_attr("attr", text, sizeof(text), &fd) && fd == -1);
	assert(fcntl(saved, F_GETFD) == -1 && errno == EBADF);
	put("attr", "");
	assert(!read_attr("attr", text, sizeof(text), &fd) && fd == -1);
	put("attr", "12345678");
	assert(read_attr("attr", text, sizeof(text), &fd) < 0 && fd == -1);
	assert(read_attr(UDC, text, sizeof(text), &fd) < 0 && fd == -1);
	assert(!unlink("attr"));
	mock_sysfs = 0;
}

static void check_events(void)
{
	struct sources s = { .fd = { {-1, POLLIN, 0}, {-1, POLLIN, 0}, {-1, POLLPRI, 0} } };
	int pair[2];
	assert(!pipe(pair));
	s.fd[FILES].fd = pair[0];
	struct inotify_event e = {.wd = -1, .mask = IN_Q_OVERFLOW};
	assert(write(pair[1], &e, sizeof(e)) == sizeof(e));
	s.fd[FILES].revents = POLLIN;
	assert(collect(&s) == (RESCAN | IMAGE_WRITE));
	e.mask = IN_IGNORED;
	assert(write(pair[1], &e, sizeof(e)) == sizeof(e));
	s.fd[FILES].revents = POLLIN;
	assert(collect(&s) == RESCAN && s.fd[FILES].fd < 0);
	close(pair[1]);

	/* A sysfs change signals both PRI and ERR. Rearm by reading offset 0.
	 * A broken attribute must be dropped rather than polled in a loop. */
	put(EVENT_SEQ, "4294967295\n");
	s.fd[USB].fd = open(EVENT_SEQ, O_RDONLY);
	assert(s.fd[USB].fd >= 0);
	s.fd[USB].revents = POLLPRI | POLLERR;
	assert(collect(&s) == DRIVE_EVENT && s.fd[USB].fd >= 0);
	assert(!collect(&s));
	put(EVENT_SEQ, "x\n");
	s.fd[USB].revents = POLLPRI;
	assert(collect(&s) == RESCAN && s.fd[USB].fd < 0);
	assert(!unlink(EVENT_SEQ));
}

int main(void)
{
	check_events();
	check_sysfs();
	struct drive d = {.seen = "0:0"};
	struct stat st;
	put(WORKER, "echo \"$@\" >> calls\n"
	    "if [ \"$1\" = --save ]; then [ ! -e fail ]; else [ ! -e offline ]; fi\n");
	put(IMAGE, "test");
	assert(stat(IMAGE, &st) == 0);
	d.observed = st.st_mtime;
	ticks(&d, 300);
	assert(!calls() && access(PENDING, F_OK));

	/* Only a missing counter means zero. A read failure, a partial
	 * generation or malformed contents must hold the save. */
	char current[48];
	assert(!generation(current) && !strcmp(current, "0:0"));
	assert(!mkdir(SEQ, 0700));
	assert(generation(current) < 0);
	assert(!rmdir(SEQ));
	put(SEQ, "");
	assert(generation(current) < 0);
	put(SEQ, "2x\n");
	assert(generation(current) < 0);
	put(SEQ, "123456789012345678900\n");
	assert(generation(current) < 0);
	put(SEQ, "4294967294\n");
	assert(!generation(current) && !strcmp(current, "4294967294:0"));
	assert(!unlink(SEQ));

	put(RUN ".boot-request", "1\n");
	ticks(&d, 3);
	assert(!calls() && !access(PENDING, F_OK));
	put("new-request", "2\n");
	assert(!rename("new-request", RUN ".boot-request"));
	ticks(&d, 3);
	assert(!calls());
	step(&d);
	assert(calls() == 1 && access(PENDING, F_OK));
	char first[80];
	assert(line("calls", first, sizeof(first)) > 0);
	assert(!strcmp(first, "--save settle 0:2"));

	put(SEQ, "3\n");
	ticks(&d, 10);
	assert(calls() == 1 && !access(PENDING, F_OK));
	put(SEQ, "4\n");
	put("fail", "");
	ticks(&d, 4);
	assert(calls() == 2 && !access(PENDING, F_OK));
	ticks(&d, 2);
	assert(calls() == 3);
	assert(!unlink("fail"));
	step(&d);
	assert(calls() == 4 && access(PENDING, F_OK));

	put("fail", "");
	put(SEQ, "6\n");
	ticks(&d, 80);
	assert(calls() == 8 && !access(PENDING, F_OK));
	assert(!unlink("fail"));
	/* Crash after the retry limit. Restore the pending generation, even
	 * when .boot-done and the image mtime have not moved. */
	put(RUN ".boot-done", "6:2\n");
	put(RUN ".bootsync-seen", "");
	d = (struct drive){0};
	init_drive(&d);
	assert(d.pending && !strcmp(d.seen, "6:2"));
	drive_step(&d, now, RESCAN);
	ticks(&d, 3);
	assert(calls() == 9 && access(PENDING, F_OK));

	assert(mkdir(UDC "/u", 0700) == 0);
	assert(!mkdir(UDC "/other", 0700));
	char file[512];
	assert(find_lun(file, sizeof(file)) < 0 && !file[0]);
	assert(!rmdir(UDC "/other"));
	assert(find_lun(file, 8) < 0 && !file[0]);
	ticks(&d, 3);
	assert(calls() == 9);
	assert(!rename("udc-device", UDC "/u/device"));
	const char *lun = UDC "/u/device/udc/u/gadget/lun0/file";
	put(lun, "foreign\n");
	ticks(&d, 3);
	assert(calls() == 9);
	put(lun, IMAGE "\n");
	ticks(&d, 3);
	assert(calls() == 9);
	put(lun, "");
	put("offline", "");
	step(&d);
	assert(calls() == 11);
	ticks(&d, 3);
	assert(calls() == 11);
	assert(!unlink("offline"));
	step(&d);
	assert(calls() == 12);
	put(lun, IMAGE "\n");
	put(SEQ, "8\n");
	ticks(&d, 4);
	assert(calls() == 13 && !access("calls", F_OK));
	assert(mkdir(RESERVE, 0700) == 0);
	put(lun, "\n");
	put(RESERVE "/ready", "");
	char pid[32];
	snprintf(pid, sizeof(pid), "%ld\n", (long)getpid());
	put(RESERVE "/pid", pid);
	ticks(&d, 120);
	assert(calls() == 13);
	/* Exercise the actual async launch path and collect the worker
	 * without racing its exit. No child should be left to poll. */
	char *args[] = {"/bin/sh", "-c", "exit 23", NULL};
	assert(!launch(args, 1));
	siginfo_t child;
	assert(waitid(P_ALL, 0, &child, WEXITED | WNOWAIT) == 0);
	reap_network();
	assert(!network_active);
	assert(waitpid(child.si_pid, NULL, WNOHANG) == -1 && errno == ECHILD);
	/* Repeated notifications are not seconds. Preserve a sub-second
	 * change and a rename whose mtime matches the previous inode. */
	put(lun, IMAGE "\n");
	put(SEQ, "10\n");
	assert(drive_step(&d, now, DRIVE_EVENT) == now + 3000);
	for (int n=0; n<250; n++) drive_step(&d, now+n, RESCAN);
	now += 2999;
	assert(calls() == 13);
	/* A queued modify with the same completed USB write sequence
	 * is only a hint. Without write_seq even a same-second write counts. */
	assert(drive_step(&d, now, IMAGE_WRITE) == now + 1);
	assert(!unlink(SEQ));
	put(SEQ, "12\n");
	assert(drive_step(&d, now-2900, DRIVE_EVENT) == now + 3000);
	now += 2999;
	drive_step(&d, now, 0);
	assert(calls() == 13);
	drive_step(&d, ++now, 0);
	assert(calls() == 14 && !d.pending);
	put("swap", "new image");
	assert(!rename("swap", IMAGE));
	drive_step(&d, now, RESCAN);
	assert(d.pending);
	put("fail", "");
	now += 3000;
	for (unsigned retry=1; retry<=4; retry*=2) {
		uint64_t deadline = drive_step(&d, now, 0);
		assert(deadline == now + retry * 1000);
		int saved = calls();
		for (unsigned offset=0; offset<retry*1000; offset+=41)
			drive_step(&d, now+offset, RESCAN);
		assert(calls() == saved);
		now = deadline;
	}
	assert(!unlink("fail"));
	drive_step(&d, now, 0);
	assert(calls() == 18 && !d.pending);

	/* A missed event recovered by a periodic audit. The ejection
	 * before settle acts immediately and only returns the drive once. */
	assert(!unlink(RESERVE "/ready"));
	assert(!unlink(RESERVE "/pid"));
	assert(!rmdir(RESERVE));
	put(SEQ, "14\n");
	drive_step(&d, now, 0);
	assert(d.pending);
	put(lun, "");
	drive_step(&d, ++now, DRIVE_EVENT);
	assert(calls() == 20 && !d.pending && d.returned);
	put(lun, IMAGE "\n");
	drive_step(&d, ++now, DRIVE_EVENT);
	assert(calls() == 20);
	puts("PASS: native boot drive monitor");
	return 0;
}
