// SPDX-License-Identifier: GPL-2.0-only
/* S05 runs before readers start. Prepare the complete batch in a private
 * directory on the same filesystem. Never write through a public path. */
#include "boot.h"
#include "bits.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const struct pair {const char *from, *to;} files[] = {
#define FILE_PAIR(name) {P("/boot/" name), P("/tmp/" name)}
	FILE_PAIR("credentials.txt"), FILE_PAIR("wpa_supplicant.conf"),
	FILE_PAIR("config.txt"), FILE_PAIR("ble-bonds.dat")
};
#define COUNT (sizeof(files)/sizeof(*files))
#define DIR P("/tmp/.s05-XXXXXX")
static volatile sig_atomic_t cancelled;
static void stop(int sig) { cancelled=sig; }

static int stage(void)
{
	char dir[]=DIR;
	char temp[COUNT][sizeof(DIR)+12], old[COUNT][sizeof(DIR)+12];
	unsigned present=0, backup=0, made=0, installed=0;
	int rc=-1;
	if (!mkdtemp(dir)) return -1;
	for (unsigned i=0;i<COUNT;i++) {
		snprintf(temp[i],sizeof(temp[i]),"%s/%u",dir,i);
		snprintf(old[i],sizeof(old[i]),"%s/o%u",dir,i);
	}
	for (unsigned i=0;i<COUNT;i++) {
		struct stat st;
		if (cancelled) goto done;
		if (!lstat(files[i].from,&st)) {
			if (!S_ISREG(st.st_mode) || st.st_size>65536 ||
			    (!st.st_size && i!=2)) goto done;
			present=with_bit(present,i);
		} else if (errno!=ENOENT || i!=3) goto done;
		if (!lstat(files[i].to,&st)) {
			if (!S_ISREG(st.st_mode) || link(files[i].to,old[i])) goto done;
			backup=with_bit(backup,i);
		} else if (errno!=ENOENT) goto done;
	}
	for (unsigned i=0;i<COUNT;i++) {
		if (!contains_bit(present,i)) continue;
		if (cancelled || copy_file(files[i].from,temp[i],0600)) goto done;
		made=with_bit(made,i);
	}
	for (unsigned i=0;i<COUNT;i++) {
		if (cancelled) goto done;
		if (contains_bit(made,i)) {
			if (rename(temp[i],files[i].to)) goto done;
		} else if (contains_bit(backup,i) && unlink(files[i].to)) goto done;
		++installed;
	}
	if (!cancelled) rc=0;
done:
	for (unsigned i=0;i<COUNT;i++) {
		if (i>=installed && contains_bit(made,i)) unlink(temp[i]);
		if (rc && i<installed) {
			if (contains_bit(backup,i)) {
				if (rename(old[i],files[i].to))
					boot_log("ES_CONFIG FAIL: could not restore previous file");
			} else if (contains_bit(made,i)) unlink(files[i].to);
		} else if (contains_bit(backup,i)) unlink(old[i]);
	}
	rmdir(dir);
	return rc;
}

int stage_files(void)
{
	const int signals[]={SIGTERM,SIGINT,SIGHUP};
	struct sigaction prev[3],action={.sa_handler=stop};
	sigemptyset(&action.sa_mask);
	cancelled=0;
	int count=0;
	while (count<3 && !sigaction(signals[count],&action,&prev[count])) count++;
	int rc=count==3 ? stage() : -1;
	while (count) {
		--count;
		sigaction(signals[count],&prev[count],NULL);
	}
	return rc;
}
