// SPDX-License-Identifier: GPL-2.0-only
/* S05 owns the working FAT until sync and unmount have both succeeded.
 * No client or bootsyncd has started yet. Keep the on-flash checksum
 * separate from the snapshot to be handed to the runtime importer. */
#include "boot.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define IMAGE P("/tmp/boot.img")
#define TEMPLATE P("/etc/board/boot-template.img")
#define BOOT P("/boot")
#define COMMIT P("/usr/sbin/boot-commit")
#define DISABLED P("/run/.boot-nosave")
#define FLASH P("/run/.boot-flash-md5")
#define STAGED P("/run/.boot-staged")
#define IMAGE_BYTES 262144
#define PSRAM 0x499c0000

static int failed, mounted;
static char before[33], verified[33];

static int regular(const char *name)
{
	struct stat st;
	return !lstat(name, &st) && S_ISREG(st.st_mode);
}

static int valid_size(const char *name)
{
	struct stat st;
	return !lstat(name, &st) && S_ISREG(st.st_mode) && st.st_size == IMAGE_BYTES;
}

/* A marker is either absent or complete, even after a short write. */
static int record(const char *path, const char *line)
{
	const char *tmp = P("/run/.s05-marker");
	char buf[192];
	int n = snprintf(buf, sizeof(buf), "%s\n", line);
	if (n <= 0 || (size_t)n >= sizeof(buf) || write_text(tmp, buf, 0600) ||
	    rename(tmp, path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

void boot_fail(const char *reason)
{
	failed = 1;
	boot_log("ES_BOOT_FAT NOT-SAVED: %s", reason);
	if (record(DISABLED, reason) && !regular(DISABLED)) {
		/* With no free data blocks the empty marker still blocks later writers.
		 * If even a new inode fails, drop only the volatile working pathname. */
		int fd = open(DISABLED, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600);
		if (fd >= 0) close(fd);
		else {
			boot_log("ES_BOOT_FAT FAIL: cannot record save prohibition");
			if (unlink(IMAGE) && errno != ENOENT)
				boot_log("ES_BOOT_FAT FAIL: cannot discard working image");
		}
	}
}

static int checksum(char *hash)
{
	char line[256];
	if (!valid_size(IMAGE) ||
	    capture_cmd(ARGS(P("/usr/bin/md5sum"), IMAGE), line, sizeof(line)) ||
	    strspn(line, "0123456789abcdef") != 32 || line[32] != ' ') return -1;
	memcpy(hash, line, 32);
	hash[32] = 0;
	return 0;
}

/* /dev/mem is much larger than the reserved handoff. Copy exactly 64 pages.
 * Never truncate an inode the read-only classifier might still be using. */
static int restore(void)
{
	unsigned char page[4096];
	int in = open(P("/dev/mem"), O_RDONLY|O_CLOEXEC);
	if (in < 0) return -1;
	int out = open(IMAGE, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600);
	int rc = -1;
	if (out < 0 || lseek(in, PSRAM, SEEK_SET) != PSRAM) goto done;
	for (int left = IMAGE_BYTES; left;) {
		ssize_t n = read(in, page, left < (int)sizeof(page) ? (size_t)left : sizeof(page));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0 || write_all(out, page, n)) goto done;
		left -= n;
	}
	rc = 0;
done:
	close(in);
	if (out >= 0) {
		if (close(out)) rc = -1;
		if (rc) unlink(IMAGE);
	}
	return rc;
}

static int use_template(void)
{
	const char *tmp = P("/tmp/.s05-template");
	if (!valid_size(TEMPLATE) || copy_file(TEMPLATE, tmp, 0600) ||
	    !valid_size(tmp) || rename(tmp, IMAGE)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int choose_image(void)
{
	char state[64];
	if (!regular(IMAGE)) {
		boot_log("ES_BOOT_FAT: attempting restore from PSRAM 0x499c0000");
		if (restore()) {
			boot_fail("PSRAM read failed");
			return regular(DISABLED) ? use_template() : -1;
		}
	}
	if (chmod(IMAGE, 0600) || !valid_size(IMAGE) ||
	    classify(state, sizeof(state)))
		strcpy(state, "read-fail");
	state[strcspn(state, "\r\n")] = 0;
	/* boot-classify leaves the probe directory behind on a failed umount.
	 * Do not attach the same file twice or expose a drive in this state. */
	if (!access(P("/tmp/.classify_mnt"), F_OK)) {
		boot_fail("classification unmount failed");
		return -1;
	}
	if (!strcmp(state, "ok")) {
		boot_log("ES_BOOT_FAT: successfully restored valid FAT image from PSRAM");
		if (checksum(before) || record(FLASH, before))
			boot_fail("could not verify restored image");
		return 0;
	}
	if (!strcmp(state, "no-signature")) {
		/* Only the classifier's confirmed erased slot permits initialization. */
		boot_log("ES_BOOT_FAT: PSRAM image invalid or empty; using boot-template.img");
	} else {
		const char *why = "FAT validation failed: saved settings need recovery; changes this boot are not saved";
		if (!strcmp(state, "fat-fail")) {
			boot_log("ES_BOOT_FAT RECOVERY REQUIRED: validation failed; using template for this boot, flash is not overwritten");
		} else {
			const char *label = !strcmp(state, "mount-fail") ? "mount-fail" : "read-fail";
			boot_log("ES_BOOT_FAT NOT-SAVED: kernel %s; using template for this boot, flash is not overwritten", label);
			why = !strcmp(state, "mount-fail") ? "kernel mount-fail: changes this boot are not saved" :
				"kernel read-fail: changes this boot are not saved";
		}
		if (record(DISABLED, why)) {
			boot_fail("could not record temporary drive");
			return -1;
		}
	}
	return use_template();
}

static int mount_image(void)
{
	if (run_cmd(ARGS(P("/bin/mount"), "-t", "vfat", "-o", "loop,rw,sync,umask=0000",
			 IMAGE, BOOT), QUIET, QUIET, QUIET)) return -1;
	mounted = 1;
	return 0;
}

static int release_mount(void)
{
	/* sync(2) has no return value. syncfs reports writeback errors. */
	int fd = open(BOOT, O_RDONLY|O_DIRECTORY|O_CLOEXEC);
	int rc = fd < 0 || syncfs(fd);
	if (fd >= 0) close(fd);
	if (rc) boot_fail("drive sync failed");
	if (run_cmd(ARGS(P("/bin/umount"), BOOT), QUIET, QUIET, QUIET)) {
		boot_fail("drive unmount failed");
		return -1;
	}
	mounted = 0;
	return rc ? -1 : 0;
}

static int fallback(void)
{
	char *dir = P("/tmp/boot");
	if ((mkdir(dir, 0700) && errno != EEXIST) ||
	    run_cmd(ARGS(P("/bin/mount"), "--bind", dir, BOOT), QUIET, QUIET, QUIET))
		return -1;
	mounted = 1;
	return 0;
}

static void notices(void)
{
	if (regular(DISABLED)) {
		char reason[192] = "", message[512];
		int fd = open(DISABLED, O_RDONLY|O_NOFOLLOW);
		if (fd >= 0) {
			ssize_t n = read(fd, reason, sizeof(reason)-1);
			if (n > 0) reason[strcspn(reason, "\r\n")] = 0;
			close(fd);
		}
		snprintf(message, sizeof(message), "This boot drive is a temporary copy.\r\n\r\n"
			"The firmware could not read the saved settings\r\n(%s).\r\n\r\n"
			"The settings in flash are unchanged. Changes made\r\n"
			"here are NOT saved this boot. Update or reflash the\r\n"
			"firmware; details are on the serial console.\r\n", reason);
		if (write_text(BOOT "/NOT-SAVED.txt", message, 0600))
			boot_fail("could not mark temporary drive");
	}
	unsigned word;
	if (!board_reg(0x499bf000, &word, 0) && word == 0x45534243 &&
	    !board_reg(0x499bf010, &word, 0) && word == 0x4641494c) {
		boot_log("ES_BOOT_UPDATE FAIL: the last USB drive changes could not be saved to flash; the drive shows the previous contents");
		if (!write_text(BOOT "/UPDATE-FAILED.txt",
			"The last changes to this drive could not be saved to flash.\r\n"
			"The drive shows the previous contents. Make the changes again.\r\n"
			"Delete this file when done.\r\n", 0600)) {
			word = 0;
			board_reg(0x499bf010, &word, 1);
		}
	}
}

int open_drive(void)
{
	boot_log("ES_BOOT_FAT BEGIN");
	if (mkdir(BOOT, 0755) && errno != EEXIST) {
		boot_fail("missing /boot");
		return -1;
	}
	if (choose_image() || mount_image()) {
		boot_fail("rw mount failed; fallback bind-mount");
		if (fallback()) return -1;
	} else {
		boot_log("ES_BOOT_FAT OK: mounted /tmp/boot.img on /boot");
		if (!failed && !regular(DISABLED) &&
		    (regular(BOOT "/factory-reset") || regular(BOOT "/factory-reset.txt")) &&
		    regular(TEMPLATE)) {
			boot_log("ES_FACTORY_RESET: restoring the boot FAT template");
			if (release_mount()) return -1;
			if (use_template() || mount_image()) {
				boot_fail("factory reset mount failed");
				if (fallback()) return -1;
			}
		}
	}
	notices();
	return !failed;
}

static int save_changed(void)
{
	char edited[33], crc[32], marker[48];
	if (checksum(edited)) return -1;
	if (!strcmp(edited, before)) return 0;
	int rc = run_cmd(ARGS(COMMIT, IMAGE), QUIET, QUIET, INHERIT);
	if (rc == 2) {
		if (capture_cmd(ARGS(COMMIT, "--pending"), crc, sizeof(crc))) return -1;
		crc[strcspn(crc, "\r\n")] = 0;
		if (strlen(crc) != 8 || strspn(crc, "0123456789abcdef") != 8) return -1;
		snprintf(marker, sizeof(marker), "%.8s %s", crc, edited);
		if (record(STAGED, marker)) return -1;
		boot_log("ES_CREDENTIALS: staged until software reboot; lost on power off");
		return 0;
	}
	if (rc || checksum(verified) || strcmp(verified, edited) || record(FLASH, verified)) return -1;
	boot_log("ES_CREDENTIALS: saved to flash");
	return 0;
}

int close_drive(int ready, int modified)
{
	if (!mounted || release_mount() || !ready || failed) return 0;
	boot_log("ES_BOOT_FS SYNC_UMOUNT OK");
	if (modified && access(DISABLED, F_OK)) {
		if (errno != ENOENT || save_changed()) {
			boot_log("ES_CREDENTIALS FAIL: could not stage boot.img; a power cycle generates new credentials");
			boot_fail("could not confirm save");
			return 0;
		}
	}
	return 1;
}

int processed(void)
{
	struct stat st;
	char hash[33];
	const char *seen = P("/run/.bootsync-seen");
	/* No writer can touch IMAGE between successful post-commit verification
	 * and handoff. For all other paths, hash after unmount. */
	if (mounted || failed || (!*verified && checksum(hash)) ||
	    record(P("/run/.boot-processed"), *verified ? verified : hash) ||
	    stat(IMAGE, &st) || write_text(seen, "", 0600)) return -1;
	struct timespec times[] = {st.st_atim, st.st_mtim};
	return utimensat(AT_FDCWD, seen, times, 0);
}
