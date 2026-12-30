/* Multiboot v1 entry for the Mochi boot loader. */
	.set MAGIC, 0x1BADB002
	.set FLAGS, 0x00000003		/* page-align modules, want memory map */

	.section .multiboot, "a"
	.align 4
	.long MAGIC, FLAGS, -(MAGIC + FLAGS)

	.section .text
	.globl _start
_start:
	cli
	cld
	movl	$stack_top, %esp
	lgdt	gdt_desc
	ljmp	$0x08, $1f
1:	movw	$0x10, %cx
	movw	%cx, %ds
	movw	%cx, %es
	movw	%cx, %ss
	movw	%cx, %fs
	movw	%cx, %gs
	pushl	%ebx
	pushl	%eax
	call	loader_main
2:	hlt
	jmp	2b

/* void enter_kernel(uint32_t entry, uint32_t boot_args) */
	.globl enter_kernel
enter_kernel:
	movl	4(%esp), %ecx
	movl	8(%esp), %eax		/* XNU's _start expects boot_args in %eax */
	jmp	*%ecx

	.section .data
	.align 8
gdt:	.quad 0
	.quad 0x00cf9a000000ffff	/* 0x08: flat 32-bit code */
	.quad 0x00cf92000000ffff	/* 0x10: flat data */
gdt_desc:
	.word . - gdt - 1
	.long gdt

	.section .bss
	.align 16
	.skip 16384
stack_top:
	.section .note.GNU-stack, "", @progbits
