#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the actual hook under a private root. No sockets or device calls
# reach the host. The legacy entry is a recorder, never a host DHCP script.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p etc tmp run sys/class/net/wlan0 sys/kernel/board proc/net \
	usr/share/udhcpc/default.script.d usr/sbin
cat > mock.c <<'C'
#include <arpa/inet.h>
#include <errno.h>
#include <assert.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int open_mock(int domain, int type, int proto)
{
	assert(domain == AF_INET && type == (SOCK_DGRAM|SOCK_CLOEXEC) && !proto);
	return open("calls", O_CREAT|O_APPEND|O_WRONLY, 0600);
}

static const char *ip_text(const struct sockaddr *addr, char *buf)
{
	struct sockaddr_in ip;
	memcpy(&ip, addr, sizeof(ip));
	assert(ip.sin_family == AF_INET);
	return inet_ntop(AF_INET, &ip.sin_addr, buf, 16);
}

static int mock_ioctl(int fd, unsigned long op, void *arg)
{
	char a[16], b[16], c[16];
	if (op == SIOCADDRT || op == SIOCDELRT) {
		struct rtentry *r = arg;
		assert(!strcmp(r->rt_dev, "wlan0"));
		dprintf(fd, "%s %s %s %s %u %d\n", op == SIOCADDRT ? "add" : "del",
			ip_text(&r->rt_dst, a), ip_text(&r->rt_genmask, b),
			ip_text(&r->rt_gateway, c), r->rt_flags, r->rt_metric);
		return 0;
	}
	struct ifreq *req = arg;
	assert(!strcmp(req->ifr_name, "wlan0"));
	switch (op) {
	case SIOCGIFFLAGS: req->ifr_flags = IFF_MULTICAST; break;
	case SIOCSIFFLAGS: assert(req->ifr_flags == (IFF_MULTICAST|IFF_UP)); break;
	case SIOCSIFADDR:
		dprintf(fd, "ip %s\n", ip_text(&req->ifr_addr, a));
		if (getenv("FAIL_IP")) return -1;
		break;
	case SIOCSIFNETMASK: dprintf(fd, "mask %s\n", ip_text(&req->ifr_addr, a)); break;
	case SIOCSIFBRDADDR: dprintf(fd, "broadcast %s\n", ip_text(&req->ifr_addr, a)); break;
	default: abort();
	}
	return 0;
}
static ssize_t mock_write(int fd, const void *data, size_t len)
{
	if (getenv("FAIL_WRITE")) { errno = EIO; return -1; }
	return write(fd, data, getenv("SHORT_WRITE") && len > 3 ? 3 : len);
}
#define write mock_write
#define ROOT "."
#define socket open_mock
#define ioctl mock_ioctl
#include "lease-apply.c"
C
"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Os -Wall -Wextra -Werror \
	-I"$linux/buildroot-external/package/lab-services/src" -I"$linux/buildroot-external/package/bootsyncd/src" mock.c -o hook

script=usr/share/udhcpc/default.script
cp "$linux/m3-lab/rootfs-overlay/usr/share/udhcpc/default.script.d/01status" "$script.d"
cat > "$script" <<'END'
#!/bin/sh
echo "$1 $interface $ip" > fallback
END
chmod +x "$script.d/01status" "$script"
ln -s ../tmp/resolv.conf etc/resolv.conf
printf 'nameserver 192.0.2.8 # eth0\nnameserver 203.0.113.6 # wlan0\nkeep' > tmp/resolv.conf
echo '02:03:04:05:06:07' > sys/class/net/wlan0/address
echo 'gpio:12' > sys/kernel/board/wake_reason
printf 'used 12345\nlargest_free 456\nalloc_fail 3\n' > sys/kernel/board/nommu_pool
echo '100.99 42.01' > proc/uptime
echo 'readback error' > run/.boot-nosave
echo '/run/wpa_cfg.conf' > run/.es-wpa-conf
printf 'scan_ssid=1\nbssid=11:22\n\tssid="Lab = A"\n' > run/wpa_cfg.conf
printf '\tssid="Fallback"\n' > tmp/wpa_supplicant.conf
cat >proc/net/route <<'EOF'
Iface Destination Gateway Flags RefCnt Use Metric Mask
wlan0 00000000 010200C0 0003 0 0 0 00000000
wlan0 000033C6 020200C0 0003 0 0 0 0000FFFF
wlan0 000200C0 00000000 0001 0 0 0 00FFFFFF
eth0 00000000 030200C0 0003 0 0 0 00000000
EOF
unset staticroutes ipv6
export interface=wlan0 ip=192.0.2.12 subnet=255.255.255.0 broadcast=192.0.2.255
export router='192.0.2.1 192.0.2.2' dns='192.0.2.53 192.0.2.54'
export domain=unused.test search='lab.test test'
(umask 077; SHORT_WRITE=1 ./hook bound)
test ! -e fallback
test -L etc/resolv.conf
test "$(stat -c %a tmp/resolv.conf)" = 644
cat > expected <<'EOF'
ip 192.0.2.12
mask 255.255.255.0
broadcast 192.0.2.255
del 0.0.0.0 0.0.0.0 192.0.2.1 3 0
add 0.0.0.0 0.0.0.0 192.0.2.1 3 1
add 0.0.0.0 0.0.0.0 192.0.2.2 3 2
EOF
diff -u expected calls
cat > expected <<'EOF'
nameserver 192.0.2.8 # eth0
keep
search lab.test test # wlan0
nameserver 192.0.2.53 # wlan0
nameserver 192.0.2.54 # wlan0
EOF
diff -u expected etc/resolv.conf
cat > expected <<'EOF'
# Stamp-P4 Network Status
status=CONNECTED
wifi_mode=sta
ssid=Lab = A
ip_address=192.0.2.12
netmask=255.255.255.0
gateway=192.0.2.1 192.0.2.2
mac_address=02:03:04:05:06:07
ssh_command=ssh m5@192.0.2.12
pool_used=12345
pool_largest_free=456
pool_alloc_fail=3
wake_reason=gpio:12
boot_save=NOT-SAVED: readback error
updated_at=uptime 100s
EOF
diff -u expected run/status.txt
grep -Fxq 'CONNECTED|192.0.2.12|255.255.255.0|192.0.2.1 192.0.2.2|Lab = A|sta|12345' run/.last_status
echo '200.98 12.34' > proc/uptime
: >calls
staticroutes='0.0.0.0/0 192.0.2.10 198.51.100.0/24 192.0.2.11 203.0.113.1/32 0.0.0.0' \
	search='' ./hook renew
diff -u expected run/status.txt
grep -Fxq 'search unused.test # wlan0' tmp/resolv.conf
test "$(grep -c '^nameserver .* # wlan0$' tmp/resolv.conf)" = 2
test "$(grep -c '^del ' calls)" = 2
test "$(grep -c '^add ' calls)" = 3
grep -Fxq 'add 0.0.0.0 0.0.0.0 192.0.2.10 3 0' calls
grep -Fxq 'add 198.51.100.0 255.255.255.0 192.0.2.11 3 0' calls
grep -Fxq 'add 203.0.113.1 255.255.255.255 0.0.0.0 5 0' calls
: >calls
./hook nak
diff -u expected run/status.txt
./hook leasefail
test ! -s calls
grep -Fxq 'status=DISCONNECTED' run/status.txt
grep -Fxq 'ssid=Fallback' run/status.txt
grep -Fxq 'ssh_command=none' run/status.txt
./hook deconfig
grep -Fxq 'ip 0.0.0.0' calls
printf 'nameserver 192.0.2.8 # eth0\nkeep\n' > expected
diff -u expected tmp/resolv.conf
if FAIL_IP=1 ./hook renew; then exit 1; fi
grep -Fxq 'status=DISCONNECTED' run/status.txt
: >calls
for bad in 'a/b' 'wlan0#extra' '0123456789abcdef' ''; do
	if interface=$bad ./hook bound; then exit 1; fi
done
test ! -s calls
oversized=$(printf '%03000d' 0)
if ip="192.0.2.12$oversized" ./hook renew; then exit 1; fi
test ! -s calls
cp tmp/resolv.conf preserved
cp run/status.txt old_status
cp run/.last_status old_key
FAIL_WRITE=1 ./hook bound
cmp preserved tmp/resolv.conf
cmp old_status run/status.txt
cmp old_key run/.last_status
test -z "$(find tmp run -name '*.tmp.*')"
: >calls
staticroutes="0.0.0.0/0 192.0.2.10 $oversized" dns="192.0.2.1 $oversized" ./hook bound
if grep -E '^(add|del) ' calls; then exit 1; fi
cmp preserved tmp/resolv.conf
grep -Fxq 'status=CONNECTED' run/status.txt
: >calls
ipv6=1 ./hook renew
grep -Fxq 'renew wlan0 192.0.2.12' fallback
touch usr/sbin/avahi-autoipd
chmod +x usr/sbin/avahi-autoipd
./hook leasefail
grep -Fxq 'leasefail wlan0 192.0.2.12' fallback
rm -f usr/sbin/avahi-autoipd
chmod -x "$script.d/01status"
./hook deconfig
grep -Fxq 'deconfig wlan0 192.0.2.12' fallback
chmod +x "$script.d/01status"
test ! -s calls
touch "$script.d/90extra"
chmod +x "$script.d/90extra"
./hook bound
grep -Fxq 'bound wlan0 192.0.2.12' fallback
test ! -s calls
echo "PASS: IPv4 lease, classless routes, DNS, status and custom hook fallback"
