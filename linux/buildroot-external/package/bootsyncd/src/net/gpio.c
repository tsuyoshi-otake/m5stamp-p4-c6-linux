// SPDX-License-Identifier: GPL-2.0-only
/* Only the two C6 EN pins are allowed. One aligned write to the GPIO
	* set/clear alias, with the same values as the board bring-up routine. */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <stdint.h>

int poke(const char *address, const char *mask)
{
#ifdef NET_TEST
	(void)address;
	(void)mask;
	return 0;
#else
	unsigned int offset, bits;
	if (!strcmp(mask, "0x8000")) {
		bits = 0x8000;
		if (!strcmp(address, "0x500e0024")) offset = 0x24;
		else if (!strcmp(address, "0x500e000c")) offset = 0x0c;
		else if (!strcmp(address, "0x500e0008")) offset = 0x08;
		else return 1;
	} else if (!strcmp(mask, "0x400")) {
		bits = 0x400;
		if (!strcmp(address, "0x500e0030")) offset = 0x30;
		else if (!strcmp(address, "0x500e0018")) offset = 0x18;
		else if (!strcmp(address, "0x500e0014")) offset = 0x14;
		else return 1;
	} else return 1;
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
	if (fd < 0) return 1;
	void *base = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x500e0000);
	close(fd);
	if (base == MAP_FAILED) return 1;
	*(volatile uint32_t *)((char *)base + offset) = bits;
	if (munmap(base, 4096)) return 1;
	return 0;
#endif
}
