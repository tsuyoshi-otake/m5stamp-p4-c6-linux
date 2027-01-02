// SPDX-License-Identifier: GPL-2.0-only
/* Match test-sysinfo.sh's synthetic command output. The individual probe
 * tests exercise the real Wi-Fi, USB, dmesg and pstore implementations. */
#include "info.h"
#include <linux/utsname.h>

long __real_call6(long, long, long, long, long, long, long);

long __wrap_call6(long nr, long a, long b, long c, long d, long e, long f)
{
	if (nr!=__NR_uname) return __real_call6(nr,a,b,c,d,e,f);
	if (available(P("/uname-off"),0)) return -ENOSYS;
	*(struct new_utsname *)a=(struct new_utsname){
		.sysname="Linux", .nodename="board", .release="7.2.11",
		.version="test", .machine="riscv32", .domainname="unused"
	};
	return 0;
}

void wifi(void)
{
	if (dir_ok(P("/sys/class/net")) && !available(P("/sys/class/net/wlan0"),0)) {
		out("wlan0: not present\n");
		return;
	}
	out("wlan0 HWaddr aa:bb\n  inet addr:192.0.2.1\n"
	    "Connected\n  SSID: demo\n  freq: 2412\n");
}

void usb(void) { out("device-owned\n"); }
void recent(void) { out("booted\n"); }

void crashes(void)
{
	out(available(P("/sys/fs/pstore/dmesg-ramoops-0"),0)
	    ? "dmesg-ramoops-0\n"
	    : "no pstore record (or not root / not a pstore image)\n");
}
