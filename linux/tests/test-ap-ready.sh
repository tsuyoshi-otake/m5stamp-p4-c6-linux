#!/bin/sh
# Check the private readiness datagram, without touching UDP 67 or a real interface.
set -eu
src=$PWD/linux/buildroot-external/package
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cd "$dir"
mkdir run
cat > ready.c <<'C'
#define ROOT "."
#include <assert.h>
#include "ap.c"
static int found;
int process(const char *name, int flag) { (void)name; (void)flag; return 1; }
void wait_seconds(unsigned int secs) { (void)secs; abort(); }
int read_line(const char *name, char *buf, size_t n)
{
	(void)name;
	found++;
	snprintf(buf, n, "%ld", (long)getpid());
	return 0;
}
int main(void)
{
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	int fd = ready_open(&addr);

	int tx;
	int pair = fd < 0;
	if (pair) {
		assert(errno == EPERM || errno == EACCES);
		int sv[2];
		assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, sv));
		fd = sv[0]; tx = sv[1];
	} else {
		assert(!strcmp(addr.sun_path, getenv("M5_AP_READY")));
		tx = socket(AF_UNIX, SOCK_DGRAM, 0);
	}
	pid_t pid = getpid();
	assert(sendto(tx, &pid, sizeof(pid), MSG_NOSIGNAL, pair ? NULL : (struct sockaddr *)&addr, pair ? 0 : sizeof(addr)) == sizeof(pid));
	ready_wait(fd, addr.sun_path);
	assert(found == 1 && access(addr.sun_path, F_OK) < 0);
	assert(sendto(tx, &pid, sizeof(pid), MSG_NOSIGNAL, pair ? NULL : (struct sockaddr *)&addr, pair ? 0 : sizeof(addr)) < 0);
	close(tx);
}
C
mkdir -p proc/net
echo '0: 00000000:0043' >proc/net/udp
cc -D_GNU_SOURCE -Os -ffunction-sections -Wl,--gc-sections -I"$src/bootsyncd/src/net" ready.c -o ready
./ready
