// SPDX-License-Identifier: GPL-2.0-only
/* Startup-only copies, kept on the target filesystem until complete. */
#include "board.h"
#include "bits.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define NEW P("/run/.autorun-new")
#define WORK P("/run/.autorun-stage")
#define PATH_CAP 1024
static char orig[PATH_CAP], dest[PATH_CAP];

static int suffix(const char *name, const char *ext)
{
	size_t a = strlen(name), b = strlen(ext);
	return a >= b && !strcmp(name+a-b, ext);
}

static int file_copy(const char *src, const char *dst, int lf, int sysfs)
{
	int in = open(src, O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
	if (in < 0) return -1;
	int out = open(dst, O_WRONLY|O_NOFOLLOW|O_CLOEXEC|(sysfs ? O_TRUNC : O_CREAT|O_EXCL), 0600);
	if (out < 0) { close(in); return -1; }
	char buf[4096];
	ssize_t n;
	int bad = 0;
	while (!bad) {
		n = read(in, buf, sizeof(buf));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { bad = n < 0; break; }
		if (lf) {
			ssize_t j = 0;
			for (ssize_t i = 0; i < n; i++)
				if (buf[i] != '\r') buf[j++] = buf[i];
			n = j;
		}
		if (n) bad = write_all(out, buf, n);
	}
	if (close(out)) bad = 1;
	if (close(in)) bad = 1;
	return bad ? -1 : 0;
}

/* Use one pair of bounded paths. Keep recursive stack frames small. */
static int walk(unsigned depth, int autorun, const char *program)
{
	struct stat st;
	if (depth > 32 || lstat(orig, &st)) return -1;
	if (S_ISLNK(st.st_mode)) {
		if (autorun) return -1; /* the FAT drive cannot contain links */
		static char link[PATH_CAP];
		ssize_t n = readlink(orig, link, sizeof(link));
		if (n <= 0 || (size_t)n >= sizeof(link)) return -1;
		link[n] = 0;
		return symlink(link, dest) || lchown(dest, st.st_uid, st.st_gid) ? -1 : 0;
	}
	if (S_ISDIR(st.st_mode)) {
		if (mkdir(dest, 0700)) return -1;
		DIR *dp = opendir(orig);
		if (!dp) return -1;
		int bad = 0;
		size_t a = strlen(orig), b = strlen(dest);
		for (;;) {
			errno = 0;
			struct dirent *e = readdir(dp);
			if (!e) { bad = errno != 0; break; }
			const char *s = e->d_name;
			if (!strcmp(s, ".") || !strcmp(s, "..")) continue;
			if (!depth && program && strcmp(s, "lib") && strcmp(s, "main") &&
			    strcmp(s, "main.sh") && strcmp(s, program) &&
			    (s[0] == '.' || !suffix(s, ".py"))) continue;
			if (strlen(s)+2+a > sizeof(orig) || strlen(s)+2+b > sizeof(dest)) {
				bad = 1; break;
			}
			orig[a] = dest[b] = '/';
			strcpy(orig+a+1, s);
			strcpy(dest+b+1, s);
			if (!depth && program) {
				struct stat entry;
				if (lstat(orig, &entry)) bad = 1;
				else if (!strcmp(s, "lib") ? !S_ISDIR(entry.st_mode) : !S_ISREG(entry.st_mode))
					continue;
			}
			if (!bad) bad = walk(depth+1, autorun, program);
			if (bad) break;
		}
		orig[a] = dest[b] = 0;
		if (closedir(dp) || bad) return -1;
	} else if (!S_ISREG(st.st_mode) ||
		   file_copy(orig, dest, autorun && depth == 1 && suffix(orig, ".sh"), 0)) return -1;

	/* Keep the top of the autorun transaction private until mode and log
	 * records have also been created. */
	if (autorun && !depth) return 0;
	mode_t mode = st.st_mode & 07777;
	if (autorun) mode = S_ISDIR(st.st_mode) || (mode & 0111) ? 0755 : 0644;
	if (chown(dest, autorun ? M5_ID : st.st_uid, autorun ? M5_ID : st.st_gid)) return -1;
	return chmod(dest, mode);
}

static int copy_tree(const char *src, const char *dst, const char *program)
{
	if (strlen(src) >= sizeof(orig) || strlen(dst) >= sizeof(dest)) return -1;
	strcpy(orig, src);
	strcpy(dest, dst);
	return walk(0, !!program, program);
}

int board_copy_tree(const char *src, const char *dst, int autorun)
{
	return copy_tree(src, dst, autorun ? "auto" : NULL);
}

/* One pass covers the legacy LP, wake and autorun readers. Autorun alone
 * accepts a BOM on a later line. First matching definitions always win. */
static char lp_mode[32], lp_prog[PATH_CAP], lp_period[32];
static char deep[32] = "yes", run_mode[256], restart[8];

static char *trim(char *s)
{
	s += strspn(s, " \t");
	size_t n = strlen(s);
	while (n && (s[n-1] == ' ' || s[n-1] == '\t')) s[--n] = 0;
	return s;
}

static int read_settings(void)
{
	FILE *fp = fopen(P("/tmp/config.txt"), "r");
	if (!fp) return errno == ENOENT ? 0 : -1;
	struct field { const char *key; char *buf; size_t len; };
#define OPT(k,b) {#k, b, sizeof(b)}
	static const struct field fields[] = {
		OPT(lp_core, lp_mode), OPT(lp_program, lp_prog), OPT(lp_period, lp_period),
		OPT(deepsleep, deep), OPT(autorun, run_mode), OPT(autorun_restart, restart)
	};
#undef OPT
	unsigned seen = 0;
	int first = 1, bad = 0;
	char line[4098];
	while (fgets(line, sizeof(line), fp)) {
		size_t n = strlen(line);
		if (n && line[n-1] == '\n') line[--n] = 0;
		else if (!feof(fp)) {
			if (line[0] != '#') { bad = 1; break; }
			int c;
			do c = getc(fp); while (c != '\n' && c != EOF);
			first = 0;
			continue;
		}
		if (n && line[n-1] == '\r') line[--n] = 0;
		int bom = !strncmp(line, "\xef\xbb\xbf", 3);
		int late = bom && !first;
		first = 0;
		char *s = strchr(line, '=');
		if (!s) continue;
		*s++ = 0;
		const char *k = trim(line + (bom ? 3 : 0));
		s = trim(s);
		for (unsigned i = 0; i < sizeof(fields)/sizeof(*fields); ++i) {
			const struct field *f = &fields[i];
			if (contains_bit(seen,i) || (late && i < 4) || strcmp(k, f->key)) continue;
			seen = with_bit(seen,i);
			if (f->buf == restart) s = !strcmp(s, "yes") ? "yes" : "";
			if (f->buf == run_mode) {
				n = strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-");
				s[n] = 0;
				if (!n || !strcmp(s, "no") || !strcmp(s, "0")) s = "off";
				else if (*s == '.' || !strcmp(s, "yes") || !strcmp(s, "1")) s = "auto";
			}
			if (strlen(s) >= f->len) bad = 1;
			else strcpy(f->buf, s);
			break;
		}
	}
	if (ferror(fp)) bad = 1;
	return fclose(fp) || bad ? -1 : 0;
}

static int stage_programs(void)
{
	const char *mode = *run_mode ? run_mode : "auto";
	if (!strcmp(mode, "off")) {
		if (mkdir(WORK, 0700)) return -1;
	} else if (copy_tree(P("/boot"), WORK, mode)) return -1;
	char settings[300];
	snprintf(settings, sizeof(settings), "mode=%s restart=%d\n", mode, !strcmp(restart, "yes"));
	if (write_text(WORK "/.autorun", settings, 0644) || chown(WORK "/.autorun", M5_ID, M5_ID))
		return -1;
	const char *paths[] = {P("/run/autorun.log"), P("/run/autorun.pid")};
	for (unsigned i = 0; i < 2; ++i) {
		int fd = open(paths[i], O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC|O_WRONLY, 0600);
		if (fd < 0) {
			struct stat st;
			if (errno == EEXIST && !lstat(paths[i], &st) && S_ISREG(st.st_mode)) continue;
			return -1;
		}
		int bad = fchown(fd, M5_ID, M5_ID) || fchmod(fd, 0644);
		if (close(fd) || bad) return -1;
	}
	return chown(WORK, M5_ID, M5_ID) || chmod(WORK, 0755) || rename(WORK, NEW) ? -1 : 0;
}

static int period_ms(const char *s)
{
	int n = 0, count = 0;
	while (*s >= '0' && *s <= '9') {
		if (++count > 9) return -1;
		n = 10*n + (*s++ - '0');
	}
	if (!count) return -1;
	int mul;
	if (!strcmp(s, "ms")) mul = 1;
	else if (!*s || !strcmp(s, "s")) mul = 1000;
	else if (!strcmp(s, "m")) mul = 60000;
	else if (!strcmp(s, "h")) mul = 3600000;
	else return -1;
	return n <= 3600000 / mul ? n * mul : -1;
}

#define BOARD P("/sys/kernel/board/")
#define LP BOARD "lp_core/"
static int held, have_wake;
static char reason[64];

static void read_wake(void)
{
	FILE *fp = fopen(BOARD "wake_info", "r");
	if (!fp) return;
	char line[96];
	while (fgets(line, sizeof(line), fp)) {
		line[strcspn(line, "\n")] = 0;
		if (!strcmp(line, "button=1")) held = 1;
		else if (!strncmp(line, "wake_reason=", 12) && strlen(line+12) < sizeof(reason))
			strcpy(reason, line+12);
	}
	have_wake = 1;
	fclose(fp);
}

static void lp_start(void)
{
	if (access(LP "control", W_OK)) return;
	if (!chown(LP "memory", (uid_t)-1, M5_ID)) chmod(LP "memory", 0640);
	if (held) {
		boot_log("ES_LP: BOOT held; LP core left as it is");
		return;
	}
	const char *mode = *lp_mode ? lp_mode : "always";
	const char *prog = *lp_prog ? lp_prog : "lp.bin";
	const char *period = *lp_period ? lp_period : "1s";
	if (strcmp(mode, "always") && strcmp(mode, "sleep") && strcmp(mode, "off")) {
		boot_log("ES_LP FAIL: lp_core=%s (always, sleep or off)", mode);
		return;
	}
	char file[PATH_CAP + sizeof(ROOT) + 8];
	snprintf(file, sizeof(file), "%s%s", *prog == '/' ? ROOT : P("/boot/"), prog);
	struct stat st;
	if (!strcmp(mode, "off") || stat(file, &st) || !S_ISREG(st.st_mode)) {
		board_store(LP "control", "stop\n");
		return;
	}
	int ms = period_ms(period);
	if (ms < 0) {
		boot_log("ES_LP FAIL: lp_period=%s (0, 500ms, 1s, 1m, ... up to 1h)", period);
		return;
	}
	char cmd[80];
	snprintf(cmd, sizeof(cmd), "start mode=%s period_ms=%d\n", mode, ms);
	if (file_copy(file, LP "program", 0, 1) || board_store(LP "control", cmd))
		boot_log("ES_LP FAIL: could not start %s (too large for the LP RAM reserve?)", file);
	else boot_log("ES_LP OK: %s mode=%s period_ms=%d", file, mode, ms);
}

void start_programs(void)
{
	read_wake();
	if (read_settings()) {
		strcpy(deep, "no");
		boot_log("ES_AUTORUN FAIL: invalid configuration, programs not staged");
		return;
	}
	if (stage_programs()) boot_log("ES_AUTORUN FAIL: could not copy the program from the drive");
	else boot_log("ES_AUTORUN STAGED");
	lp_start();
}

void wake_setup(void)
{
	if (!have_wake) return;
	boot_log("ES_WAKE: reason=%s button=%d", reason, held);
	if (held) write_text(P("/run/.autorun-hold"), "", 0600);
	if (!strcmp(deep, "no")) boot_log("ES_WAKE: deepsleep=no in config.txt; root only");
	else if (strcmp(deep, "yes"))
		boot_log("ES_WAKE FAIL: invalid deepsleep=%s in config.txt; root only", deep);
	else {
		const char *names[] = {"deep_sleep", "sleep_memory"};
		for (unsigned i = 0; i < 2; ++i) {
			char path[sizeof(BOARD)+16];
			snprintf(path, sizeof(path), "%s%s", BOARD, names[i]);
			if (chown(path, (uid_t)-1, M5_ID) || chmod(path, 0660))
				boot_log("ES_WAKE FAIL: could not open %s to group m5", names[i]);
		}
	}
}
