// SPDX-License-Identifier: GPL-2.0-only
/* Keep the shim's erased verdict mandatory. A damaged signature on its own
 * must never authorize writing the factory template to flash. */
#include "boot.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define IMAGE P("/tmp/boot.img")
#define PROBE P("/tmp/.classify_mnt")

static const char *verdict(void)
{
	char args[2048];
	FILE *f = fopen(P("/proc/cmdline"),"r");
	if (f) {
		char *line = fgets(args,sizeof(args),f);
		fclose(f);
		char *save;
		for (char *opt = line ? strtok_r(line," \t\n",&save) : NULL;
		     opt; opt = strtok_r(NULL," \t\n",&save)) {
			if (!strcmp(opt,"es_bootfat=read-fail")) return "read-fail";
			if (!strcmp(opt,"es_bootfat=mount-fail")) return "mount-fail";
		}
	}
	int erased = 0;
	f = fopen(P("/sys/kernel/board/bootfat"),"r");
	if (f) {
		char state[32];
		int ok = fgets(state,sizeof(state),f) != NULL;
		fclose(f);
		if (!ok) return "read-fail";
		state[strcspn(state,"\r\n")] = 0;
		if (!strcmp(state,"failed")) return "read-fail";
		erased = !strcmp(state,"erased");
	} else if (errno != ENOENT) return "read-fail";

	unsigned char b[512];
	struct stat st;
	int fd = open(IMAGE,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
	if (fd < 0) return "read-fail";
	int bad = fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size != 262144 ||
		  read(fd,b,sizeof(b)) != (ssize_t)sizeof(b);
	if (close(fd) || bad) return "read-fail";
	if (erased) return b[11]==255 && b[12]==255 && b[510]==255 && b[511]==255 ?
			   "no-signature" : "read-fail";
	if (b[11] || b[12]!=2 || b[510]!=0x55 || b[511]!=0xaa) return "read-fail";

	/* Reuse the full FAT validator, including the RAM-only dirty bit repair. */
	int rc = run_cmd(ARGS(P("/usr/sbin/boot-commit"),"--check-fat",IMAGE),QUIET,QUIET,QUIET);
	if (rc) return rc == 2 ? "fat-fail" : "read-fail";
	if (mkdir(PROBE,0700)) return "mount-fail";
	rc = run_cmd(ARGS(P("/bin/mount"),"-t","vfat","-o","ro,loop",IMAGE,PROBE),
		     QUIET,QUIET,QUIET);
	if (!rc && run_cmd(ARGS(P("/bin/umount"),PROBE),QUIET,QUIET,QUIET))
		return "mount-fail";
	return !rmdir(PROBE) && !rc ? "ok" : "mount-fail";
}

int classify(char *word, size_t cap)
{
	const char *s = verdict();
	if (strlen(s)>=cap) return -1;
	strcpy(word,s);
	return 0;
}
