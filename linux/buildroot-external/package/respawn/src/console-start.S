/* SPDX-License-Identifier: GPL-2.0-only */
/* Linux RV32 bFLT initial stack: argc, argv[], NULL, envp[], NULL. */
#include <asm/unistd.h>

	.text
	.global _start
_start:
	lw a0, 0(sp)
	addi a1, sp, 4
	slli a2, a0, 2
	add a2, a2, a1
	addi a2, a2, 4
	andi sp, sp, -16
	/* Use a real GOT entry so ld-elf2flt selects its RISC-V PIC path. */
	.option push
	.option pic
	la t0, main
	.option pop
	jalr t0
	li a7, __NR_exit
	ecall

.macro raw name, number
	.global tty_\name
tty_\name:
	li a7, \number
	ecall
	ret
.endm

raw ioctl, __NR_ioctl
raw ppoll, __NR_ppoll_time64
raw write, __NR_write
raw execve, __NR_execve
raw delay, __NR_clock_nanosleep_time64
raw probe, __NR_faccessat
