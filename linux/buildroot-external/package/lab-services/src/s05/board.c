// SPDX-License-Identifier: GPL-2.0-only
/* RAM, writable overlays, clock floor and USB handoff in S05 order. */
#include "board.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <time.h>
#include <unistd.h>

/* sysfs/procfs attributes cannot be chmod'ed or replaced by rename. */
int board_store(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) return -1;
	int bad = write_all(fd, text, strlen(text));
	return close(fd) || bad ? -1 : 0;
}

static void tune_memory(void)
{
	const char *min_free = "1024\n";
	if (!access(P("/etc/board/default-hostname"), F_OK)) {
		min_free = "768\n";
#if M5_TAB5
		/* Match the old Tab5 low watermark while giving kswapd room to work. */
		if (!access(P("/proc/sys/vm/min_free_kbytes"), W_OK) &&
		    !board_store(P("/proc/sys/vm/watermark_scale_factor"), "240\n"))
			min_free = "640\n";
#endif
		FILE *fp = fopen(P("/proc/self/mountinfo"), "r");
		if (fp) {
			char line[1024];
			while (fgets(line, sizeof(line), fp)) {
				char *save, *dev, *where;
				if (!strtok_r(line, " ", &save) || !strtok_r(NULL, " ", &save))
					continue;
				dev = strtok_r(NULL, " ", &save);
				if (!dev || !strtok_r(NULL, " ", &save)) continue;
				where = strtok_r(NULL, " ", &save);
				if (!where || strcmp(where, "/")) continue;
				if (!strcmp(dev, "31:0") && strstr(save, " - squashfs "))
					board_store(P("/sys/class/bdi/31:0/read_ahead_kb"), "0\n");
				break;
			}
			fclose(fp);
		}
	}
	board_store(P("/proc/sys/vm/min_free_kbytes"), min_free);
	board_store(P("/proc/sys/vm/vfs_cache_pressure"), "500\n");
	board_store(P("/proc/sys/vm/watermark_boost_factor"), "0\n");
	board_store(P("/proc/sys/fs/protected_symlinks"), "1\n");
	board_store(P("/proc/sys/fs/protected_hardlinks"), "1\n");
	board_store(P("/proc/sys/fs/protected_regular"), "2\n");
	board_store(P("/proc/sys/kernel/dmesg_restrict"), "1\n");
	board_store(P("/proc/sys/kernel/kptr_restrict"), "1\n");
	board_store(P("/proc/sys/kernel/panic_on_oops"), "1\n");
}

/* UTC build_date=YYYY-MM-DDTHH:MM:SSZ. Never step a running RTC backwards. */
static int leap(int y)
{
	return !(y % 4) && ((y % 100) || !(y % 400));
}

static time_t build_time(const char *s)
{
	static const char fmt[] = "0000-00-00T00:00:00Z";
	static const unsigned char days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
	int v[7] = {0};
	int field = 0;
	for (size_t i = 0; fmt[i]; i++) {
		if (fmt[i] == '0') {
			if (s[i] < '0' || s[i] > '9') return 0;
			v[field] = v[field]*10 + (s[i]-'0');
		} else if (s[i] != fmt[i]) return 0;
		else ++field;
	}
	if (s[20] && s[20] != '\n') return 0;
	int y = v[0], m = v[1], d = v[2];
	if (y < 1970 || m < 1 || m > 12 || d < 1 || d > days[m-1] + (m == 2 && leap(y)) ||
	    v[3] >= 24 || v[4] >= 60 || v[5] >= 60) return 0;
	for (int i = 1970; i < y; ++i) d += 365 + leap(i);
	for (int i = 1; i < m; ++i) d += days[i-1] + (i == 2 && leap(y));
	return (time_t)(d-1)*86400 + v[3]*3600 + v[4]*60 + v[5];
}

static void clock_floor(void)
{
	struct timespec now;
	if (clock_gettime(CLOCK_REALTIME, &now) || now.tv_sec >= 1767225600) return;
	FILE *fp = fopen(P("/etc/build-info"), "r");
	if (!fp) return;
	char line[256];
	while (fgets(line, sizeof(line), fp)) {
		if (strncmp(line, "build_date=", 11)) continue;
		struct timespec floor = {.tv_sec = build_time(line+11)};
		if (floor.tv_sec > now.tv_sec) clock_settime(CLOCK_REALTIME, &floor);
		break;
	}
	fclose(fp);
}

static int entries(const char *path)
{
	DIR *dp = opendir(path);
	if (!dp) return 0;
	int n = 0;
	struct dirent *e;
	while ((e = readdir(dp)))
		if (e->d_name[0] != '.') n++;
	closedir(dp);
	return n;
}

static void pstore(void)
{
	FILE *fp = fopen(P("/proc/filesystems"), "r");
	if (!fp) return;
	char line[80];
	while (fgets(line, sizeof(line), fp)) {
		char *fs = line + strcspn(line, "\t ");
		fs += strspn(fs, "\t ");
		if (strcmp(fs, "pstore\n")) continue;
		const char *dir = P("/sys/fs/pstore");
		if (access(dir, F_OK)) break;
		if (mount("pstore", dir, "pstore", MS_NOSUID|MS_NODEV|MS_NOEXEC, NULL))
			boot_log("ES_PSTORE FAIL: mount");
		else boot_log("ES_PSTORE OK: %d record(s) in /sys/fs/pstore", entries(dir));
		break;
	}
	fclose(fp);
}

static void logs(void)
{
	mode_t mask = umask(077);
	if (!access(P("/sbin/syslogd"), X_OK))
		run_cmd(ARGS(P("/sbin/syslogd"), "-O", P("/run/messages"), "-s", "32", "-b", "1"),
			QUIET, QUIET, QUIET);
	umask(mask);
	const char *files[] = {P("/var/run/utmp"), P("/var/log/wtmp"), P("/var/log/wtmp.1")};
	for (unsigned i = 0; i < sizeof(files)/sizeof(*files); i++) {
		int fd = open(files[i], O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC, 0600);
		if (fd < 0 || fchown(fd, 0, UTMP_GID) || fchmod(fd, 0664))
			boot_log("ES_LOGIN_RECORDS FAIL: %s", files[i]);
		if (fd >= 0) close(fd);
	}
	pstore();
}

int setup_ram(void)
{
	boot_log("ES_TMPFS BEGIN");
	mkdir(P("/tmp"), 0755);
	/* ext2 on brd supplies an actual 2 MiB limit on NOMMU. */
	if (!run_cmd(ARGS(P("/sbin/mke2fs"), "-q", "-m", "2", "-i", "4096", P("/dev/ram0")),
		     QUIET, QUIET, QUIET) &&
	    !mount(P("/dev/ram0"), P("/tmp"), "ext2", MS_NOATIME, NULL)) {
		if (chmod(P("/tmp"), 01777)) return -1;
		rmdir(P("/tmp/lost+found"));
		boot_log("ES_TMPFS OK: ext2 on /dev/ram0");
	} else {
		boot_log("ES_TMPFS FAIL: no /dev/ram0 ext2, /tmp is uncapped ramfs");
		if (mount("tmpfs", P("/tmp"), "tmpfs", 0, "mode=1777")) return -1;
	}
	mkdir(P("/run"), 0755);
	if (mount("tmpfs", P("/run"), "tmpfs", 0, "mode=0755,size=512k")) return -1;
	mount("devpts", P("/dev/pts"), "devpts", MS_REMOUNT, "gid=5,mode=620,ptmxmode=0666");
	tune_memory();
	clock_floor();
	logs();

	boot_log("ES_OVERLAY BEGIN");
	static const char *const dirs[] = {"/home", "/root", "/var/lib"};
	mkdir(P("/tmp/rw"), 0755);
	mkdir(P("/tmp/rw/var"), 0755);
	for (unsigned i = 0; i < sizeof(dirs)/sizeof(*dirs); ++i) {
		char src[512], dst[512];
		snprintf(src, sizeof(src), "%s%s", ROOT, dirs[i]);
		snprintf(dst, sizeof(dst), "%s%s", P("/tmp/rw"), dirs[i]);
		mkdir(src, 0755);
		if (board_copy_tree(src, dst, 0) || mount(dst, src, NULL, MS_BIND, NULL))
			boot_log("ES_OVERLAY FAIL: %s", dirs[i]);
		else boot_log("ES_OVERLAY OK: %s", dirs[i]);
	}
	boot_log("ES_OVERLAY COMPLETE");
	return 0;
}

/* Same 4 KiB shared mapping and volatile 32-bit access as devmem. */
int board_reg(unsigned long offset, unsigned *value, int writing)
{
	if (offset & 3) return -1;
	int fd = open(P("/dev/mem"), (writing ? O_RDWR : O_RDONLY) | O_SYNC | O_CLOEXEC);
	if (fd < 0) return -1;
	void *base = mmap(NULL, 4096, PROT_READ | (writing ? PROT_WRITE : 0),
			  MAP_SHARED, fd, offset & ~4095UL);
	close(fd);
	if (base == MAP_FAILED) return -1;
	volatile unsigned *reg = (volatile unsigned *)((char *)base + (offset & 4095));
	if (writing) *reg = *value;
	else *value = *reg;
	return munmap(base, 4096);
}

static void serial_arg(char arg[64])
{
	strcpy(arg, "iSerialNumber=");
	char *dst = arg + strlen(arg);
	FILE *fp = fopen(P("/sys/class/net/wlan0/address"), "r");
	if (fp) {
		int ch;
		while ((ch = fgetc(fp)) != EOF && ch != '\n' && dst < arg+63)
			if (ch != ':') *dst++ = ch;
		fclose(fp);
		*dst = 0;
		if (dst > arg+14) return;
	}
	strcpy(dst, "STAMP_P40001");
	fp = fopen(P("/tmp/credentials.txt"), "r");
	if (!fp) return;
	char line[256];
	while (fgets(line, sizeof(line), fp)) {
		if (strncmp(line, "device_id=", 10)) continue;
		size_t n = strspn(line+10, "0123456789ABCDEF");
		if (n && n <= 40) {
			memcpy(dst + 8, line + 10, n);
			dst[8+n] = 0;
		}
		break;
	}
	fclose(fp);
}

static void export_drive(void)
{
	boot_log("ES_USB_GADGET STARTING");
	char arg[64], state[64];
	serial_arg(arg);
	if (!run_cmd(ARGS(P("/sbin/modprobe"), "g_mass_storage", "file=/tmp/boot.img",
			  "removable=1", "stall=0", arg), QUIET, INHERIT, INHERIT))
		boot_log("ES_USB_GADGET LOADED: g_mass_storage enabled");
	else if (!run_cmd(ARGS(P("/sbin/modprobe"), "g_mass_storage"), QUIET, INHERIT, INHERIT))
		boot_log("ES_USB_GADGET LOADED: g_mass_storage enabled (modprobe.d)");
	else {
		boot_log("ES_USB_GADGET FAIL");
		return;
	}
	unsigned pullup = 0x00163000;
	if (capture_cmd(ARGS(P("/usr/sbin/usb-lun"), "state"), state, sizeof(state)) ||
	    (strcmp(state, "host-owned") && strcmp(state, "host-owned\n")))
		boot_log("ES_USB_GADGET FAIL: no verified backing file");
	else if (board_reg(0x50080000, &pullup, 1))
		boot_log("ES_USB_GADGET FAIL: D+ enable failed");
	else {
		boot_log("ES_USB_GADGET OK: g_mass_storage enabled");
		boot_log("ES_USB_GADGET ATTACH: D+ pullup enabled (0x00163000)");
	}
}

void finish_board(int drive_ready)
{
	int has_udc = entries(P("/sys/class/udc")) > 0;
	if (!has_udc)
		boot_log("ES_USB_GADGET SKIP: no USB device controller; use boot-edit for the drive's files");
	else if (drive_ready && !access(P("/tmp/boot.img"), F_OK))
		export_drive();
	if (!access(P("/usr/sbin/seedrng"), X_OK)) {
		mkdir(P("/var/lib/seedrng"), 0755);
		if (!run_cmd(ARGS(P("/usr/sbin/seedrng")), QUIET, INHERIT, INHERIT))
			boot_log("ES_SEEDRNG OK");
	}
	if (has_udc && !access(P("/dev/mem"), R_OK)) {
		unsigned cfg = 0, sts = 0, ctl = 0, otg = 0;
		board_reg(0x50040800, &cfg, 0);
		board_reg(0x50040808, &sts, 0);
		board_reg(0x50040804, &ctl, 0);
		board_reg(0x50040000, &otg, 0);
		boot_log("ES_DWC2_STATUS: DCFG=0x%08X DSTS=0x%08X DCTL=0x%08X GOTGCTL=0x%08X",
			 cfg, sts, ctl, otg);
	}
}
