# Mochi: program entry, system calls and signal return for x86_64 Darwin.
	.text
	.globl	start, _syscall6, _fork, _pipe, _sigtramp, _threadstart, _errno
	.p2align 4
start:
	xorl	%ebp, %ebp
	movq	(%rsp), %rdi			# argc
	leaq	8(%rsp), %rsi			# argv
	leaq	8(%rsi,%rdi,8), %rdx		# envp
	andq	$-16, %rsp
	call	__start_c
	ud2

# long syscall6(int number, a, b, c, d, e, f)
	.p2align 4
_syscall6:
	movl	%edi, %eax
	orl	$0x2000000, %eax		# class: Unix
	movq	%rsi, %rdi
	movq	%rdx, %rsi
	movq	%rcx, %rdx
	movq	%r8, %r10
	movq	%r9, %r8
	movq	8(%rsp), %r9
	syscall
	jc	1f
	ret
1:	movl	%eax, _errno(%rip)
	movq	$-1, %rax
	ret

	.p2align 4
_fork:	movl	$0x2000002, %eax
	syscall
	jc	1b
	testl	%edx, %edx			# 1 in the child
	jz	2f
	xorl	%eax, %eax
2:	ret

	.p2align 4
_pipe:	movq	%rdi, %r9
	movl	$0x200002a, %eax
	syscall
	jc	1b
	movl	%eax, (%r9)
	movl	%edx, 4(%r9)
	xorl	%eax, %eax
	ret

# Entered by the kernel: rdi handler, esi style, edx signal, rcx siginfo,
# r8 ucontext, r9 token.
	.p2align 4
_sigtramp:
	pushq	%rbp
	movq	%rsp, %rbp
	pushq	%rbx
	pushq	%r12
	pushq	%r13
	pushq	%r14
	andq	$-16, %rsp
	movq	%r8, %rbx
	movl	%esi, %r12d
	movq	%r9, %r13
	movq	%rdi, %rax
	movl	%edx, %edi
	movq	%rcx, %rsi
	movq	%r8, %rdx
	call	*%rax
	movq	%rbx, %rdi
	movl	%r12d, %esi
	movq	%r13, %rdx
	movl	$0x20000b8, %eax		# sigreturn
	syscall
	ud2

# A new thread: rdi pthread, esi port, rdx function, rcx argument.
	.p2align 4
_threadstart:
	andq	$-16, %rsp
	pushq	%rsi
	pushq	%rsi
	movq	%rcx, %rdi
	call	*%rdx
	popq	%rdx				# port
	xorl	%edi, %edi
	xorl	%esi, %esi
	xorl	%r10d, %r10d
	movl	$0x2000169, %eax		# bsdthread_terminate
	syscall
	ud2

	.comm	_errno, 4, 2
