/* SPDX-License-Identifier: GPL-2.0-only */
/* Linux RV32 bFLT. Use only the syscalls required by the responder.
 * No libc startup, environment, heap or global-pointer setup. */
#include <asm/unistd.h>

	.text
	.global _start
_start:
	lw a0, 0(sp)
	addi a1, sp, 4
	andi sp, sp, -16
	/* Use a real GOT entry so ld-elf2flt selects its RISC-V PIC path. */
	.option push
	.option pic
	la t0, main
	.option pop
	jalr t0
	li a7, __NR_exit
	ecall

/* Return negative Linux error numbers unchanged. */
.macro raw name, number
	.global mdns_\name
mdns_\name:
	li a7, \number
	ecall
	ret
.endm

raw socket, __NR_socket
raw bind, __NR_bind
raw setsockopt, __NR_setsockopt
raw ioctl, __NR_ioctl
raw uname, __NR_uname
raw recvfrom, __NR_recvfrom
raw sendto, __NR_sendto
raw close, __NR_close
raw clock_nanosleep, __NR_clock_nanosleep_time64
raw write, __NR_write
