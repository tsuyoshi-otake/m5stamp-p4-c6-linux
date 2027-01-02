// SPDX-License-Identifier: GPL-2.0-only
/* One-shot M3-lab status, in the same order as the reference script.
 * No shell, subprocesses, writable status files, or heap. */
#include "info.h"
#include "scan.h"
#include <linux/utsname.h>

/* Stream text verbatim, including a missing final newline. The ceiling
 * is well above the status writer's output and bounds malformed sources. */
static void text_file(const char *path, const char *absent)
{
	int fd=open_read(path);
	if (fd<0) { out(absent); return; }
	size_t left=1024*1024;
	while (left) {
		int n=read_fd(fd,scratch,left<sizeof(scratch)?left:sizeof(scratch));
		if (n<=0) {
			if (n<0 && left==1024*1024) out(absent);
			break;
		}
		emit(scratch,n);
		left-=n;
	}
	close_fd(fd);
}

/* The three fields are at the beginning of Linux /proc/meminfo.
 * Skip unrelated lines without allocating a copy of the file. */
static void memory(void)
{
	int fd=open_read(P("/proc/meminfo"));
	if (fd<0) return;
	size_t n=0;
	while (n<sizeof(scratch)) {
		int got=read_fd(fd,scratch+n,sizeof(scratch)-n);
		if (got<=0) break;
		n+=got;
	}
	close_fd(fd);
	unsigned fields=0;
	for (size_t i=0;i<n && fields<3;) {
		const unsigned char *p=scratch+i;
		size_t bytes=line_bytes(p,n-i);
#define STARTS(s) (bytes>=sizeof(s)-1 && !memcmp(p,s,sizeof(s)-1))
		if (STARTS("MemTotal:") || STARTS("MemFree:") || STARTS("MemAvailable:")) {
			emit(p,bytes);
			if (p[bytes-1]!='\n') out("\n");
			fields++;
		}
#undef STARTS
		i+=bytes;
	}
}

static void kernel(void)
{
	struct new_utsname u;
	if (!SC(__NR_uname,&u,0,0,0,0,0)) {
		out(u.sysname); out(" "); out(u.nodename); out(" ");
		out(u.release); out(" "); out(u.version); out(" ");
		out(u.machine); out(" GNU/Linux");
	}
	out("\n");
}

int main(void)
{
	out("== release ==\n");
	text_file(P("/etc/build-info"),"unknown\n");
	out("kernel: ");
	kernel();
	out("== uptime / load ==\n");
	text_file(P("/proc/uptime"),"");
	text_file(P("/proc/loadavg"),"");
	out("== memory (kB) ==\n");
	memory();
	out("== nommu pool (bytes) ==\n");
	text_file(P("/sys/kernel/board/nommu_pool"),"nommu_pool: not available\n");
	out("== wake (deep sleep) ==\n");
	text_file(P("/sys/kernel/board/wake_info"),"wake_info: not available\n");
	out("== wi-fi ==\n");
	wifi();
	text_file(P("/run/status.txt"),"");
	out("== usb lun ==\n");
	usb();
	out("== recent kernel log ==\n");
	recent();
	out("== last crash ==\n");
	crashes();
	return flush();
}
