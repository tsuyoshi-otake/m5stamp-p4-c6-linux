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
#define ROOT "board"
#define main supervisor_main
#include "../buildroot-external/package/bootsyncd/src/bootsyncd.c"
#undef main
#undef fstatfs

void network_tick(void) {}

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
	while (count--) drive_tick(d);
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

int main(void)
{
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
	drive_tick(&d);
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
	drive_tick(&d);
	assert(calls() == 4 && access(PENDING, F_OK));

	put("fail", "");
	put(SEQ, "6\n");
	ticks(&d, 80);
	assert(calls() == 8 && !access(PENDING, F_OK));
	assert(!unlink("fail"));
	d.pending = 1;
	d.attempts = 0;
	d.quiet = 0;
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
	drive_tick(&d);
	assert(calls() == 11);
	ticks(&d, 3);
	assert(calls() == 11);
	assert(!unlink("offline"));
	drive_tick(&d);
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
	puts("PASS: native boot drive monitor");
	return 0;
}
