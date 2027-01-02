// SPDX-License-Identifier: GPL-2.0-only
#include "boot.h"
#include <stdio.h>
#include <string.h>

#ifdef S05_PROBE
static void phase(char c) { (void)write_all(8,&c,1); }
#else
#define phase(c) ((void)0)
#endif

static int start(void)
{
	if (setup_ram()) {
		boot_log("ES_TMPFS FAIL: cannot prepare writable storage");
		return 1;
	}
	phase('f');
	int ready=open_drive();
	phase('r');
	int changed=-1;
	if (ready>=0 && !init_defaults()) changed=init_credentials();
	if (changed<0) {
		boot_fail("configuration initialization failed");
		if (ready>=0) close_drive(0,0);
		return 1;
	}
	phase('a');
	if (stage_files()) {
		boot_fail("configuration staging failed");
		close_drive(0,0);
		return 1;
	}
	phase('s');
	apply_accounts();
	start_programs();
	phase('p');
	ready=close_drive(ready,changed);
	phase('u');
	wake_setup();
	if (ready && processed()) {
		boot_fail("cannot record processed drive");
		ready=0;
	}
	finish_board(ready);
	return 0;
}

int main(int argc,char **argv)
{
	if (argc==1 || !*argv[1] || !strcmp(argv[1],"start")) return start();
	fprintf(stderr,"Usage: %s start\n",argv[0]);
	return 1;
}
