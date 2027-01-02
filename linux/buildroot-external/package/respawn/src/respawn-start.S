/* SPDX-License-Identifier: GPL-2.0-only */
#define __ASSEMBLY__ 1
#include <asm/unistd.h>
#include <linux/sched.h>
#include <asm/signal.h>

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

	/* Linux calls here take at most five register-sized arguments. */
	.global raw_call
raw_call:
	mv a7, a0
	mv a0, a1
	mv a1, a2
	mv a2, a3
	mv a3, a4
	mv a4, a5
	ecall
	ret

#ifndef M5_NO_SPAWN
	.global spawn
spawn:
	/* Like vfork, suspend the parent until exec or exit. Start the child
	 * below this call boundary, never returning through a shared C frame. */
	mv t0, a0
	li a0, CLONE_VM | CLONE_VFORK | SIGCHLD
	mv a1, sp
	li a7, __NR_clone
	ecall
	bnez a0, 1f
	mv a0, t0
	tail child_exec
1:	ret
#endif
