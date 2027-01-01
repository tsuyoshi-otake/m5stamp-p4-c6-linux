/* SPDX-License-Identifier: GPL-2.0-only */
#define __ASSEMBLY__ 1
#include <asm/unistd.h>

	.text
	.global _start
_start:
	/* Linux RV32 bFLT stack: argc, argv[], NULL, envp[], NULL. */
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
